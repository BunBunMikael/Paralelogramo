# Emulator architecture and integration plan

This document records the intended boundaries for a native Horizon application. It is a project plan, not a claim that any emulator subsystem is already integrated.

## Application layers

```
Switch application
  ├── SD browser / runtime / input / audio / video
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

The frontend should only browse, select a ROM, enter emulation, and return when the core stops. It must not own CPU, RSP, RDP, or save-state logic.

## Graphics: ParaLLEl-RDP and NVK

Use the exact ParaLLEl-RDP revision bundled by ares. It is pinned as a Git submodule at `third_party/parallel-rdp`, commit `1cecd042b2619bc505c12bfdc713808386f2b54d`, from https://github.com/Themaister/parallel-rdp.

The target graphics stack is **ParaLLEl-RDP running through the project's NVK Switch Vulkan implementation**. Do not treat the absence of a conventional Horizon Vulkan driver as a reason to abandon this path, and do not replace it with an unrelated renderer or prematurely rewrite it for Deko3D.

The integration adapter must provide RDRAM access, collect DPC commands from RDRAM or RSP DMEM in XBUS mode, preserve incomplete command boundaries, enqueue complete commands in order, synchronize on SyncFull before DP interrupt delivery, forward VI register writes, and present ParaLLEl-RDP scanout. The ares Vulkan adapter is the integration reference, not a source for importing ares's CPU or machine core.

The immediate platform task is to compare the pinned renderer's actual Vulkan requirements with the capabilities exposed by the Switch NVK implementation: API version, compute shader support, storage formats and features, timeline/synchronization primitives, memory allocation/import, and host-memory sharing. If a required extension is absent, determine whether upstream staging-buffer paths cover it before changing the renderer architecture.

## RSP: ParaLLEl-RSP

Use ParaLLEl-RSP as the RSP implementation target. Audit its portable interpreter path and licensing before integration; avoid bringing in a JIT or GNU Lightning unless the chosen execution path requires it. It is not the VR4300 CPU.

Reference: https://github.com/libretro/parallel-rsp

## Main CPU: VR4300

A separate VR4300 implementation is required. CEN64 remains a candidate for code-level evaluation, not an adopted dependency. Its CPU, CP0/CP1, TLB, cache, exception, and bus access logic must be evaluated as a coherent unit; isolated opcode handlers are not a sound porting strategy.

Reference: https://github.com/n64dev/cen64

## Machine bus and scheduler

The CPU, RSP, and RDP share one physical memory model and coordinated event timeline. The CPU writes RCP registers and memory; RSP/RDP consume commands and raise interrupts asynchronously.

The machine owns RDRAM, address decoding, MMIO, interrupt aggregation, device DMA, event scheduling, cartridge/PIF behavior, and save-device selection. Current base RDRAM is 4 MiB; Expansion Pak support remains to be implemented.

## Remaining devices

- **VI:** scanline timing, interrupt generation, framebuffer selection, and presentation.
- **AI:** DMA queue timing, audio sample-rate conversion, and libnx audio output.
- **PI:** cartridge DMA and save-device transfers.
- **SI/PIF:** controller polling, serial transfers, boot protocol, and CIC behavior.
- **Save devices:** EEPROM 4K/16K, SRAM, and FlashRAM, selected per cartridge.

## Test strategy

1. Keep the devkitA64 NRO build manual; trigger it at substantial milestones rather than every small commit.
2. Add host-side tests for pure components and device register/DMA behavior.
3. Add public CPU/RSP conformance ROMs before commercial-game testing.
4. Test RDP conformance independently of full game boot.
5. Add end-to-end boot tests with small homebrew before expanding compatibility.

## Current implementation boundary

The application shell, SD browser, ROM loader/byte-order normalization, base 4 MiB RDRAM, cartridge reads, MI registers, initial SP/DPC/VI/AI/PI/SI register files, SP local memory DMA, PI cartridge-to-RDRAM DMA, and SI/PIF 64-byte DMA are implemented as the current foundation. These device paths are preliminary register-level models, not complete cycle-accurate devices: there is no VR4300 execution, RSP instruction execution, DPC-to-ParaLLEl-RDP submission, VI timing/scanout, AI playback, controller protocol, boot/CIC emulation, or save-device implementation yet.
