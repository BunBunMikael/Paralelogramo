# Emulator architecture and integration plan

This document records the architecture, current integration boundaries, and remaining work for the native Horizon application. Source integration does not imply build or hardware validation.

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

## Graphics: ParaLLEl-RDP + NVK

Use the exact ParaLLEl-RDP revision bundled by ares as the starting point. The dependency is pinned as a Git submodule at `third_party/parallel-rdp`, commit `1cecd042b2619bc505c12bfdc713808386f2b54d`, from https://github.com/Themaister/parallel-rdp.

The current source adapts ares's N64 command-processor integration: DPC command collection from RDRAM or RSP DMEM (XBUS), partial-command preservation, ordered submission to `RDP::CommandProcessor`, SyncFull timeline synchronization before DP interrupt delivery, VI register forwarding, and synchronous ParaLLEl-RDP scanout. The frontend presents returned RGBA frames through libnx. This path has not yet been built or validated on Switch.

**The intended Switch graphics backend is NVK.** The integration must target the NVK Vulkan implementation available on Switch. Validate the exact Vulkan version, compute shader support, storage formats, synchronization primitives, memory import/export, and the renderer's external-memory requirements against the pinned ParaLLEl-RDP revision. Do not redirect this project to Deko3D or replace ParaLLEl-RDP with another renderer. If a required NVK feature is missing, resolve that compatibility gap in the adapter or renderer integration and document the concrete blocker.

Upstream: https://github.com/Themaister/parallel-rdp

## RSP: ParaLLEl-RSP

ParaLLEl-RSP is integrated separately from the RDP. It is a programmable signal processor, not the VR4300 CPU. The upstream JIT and debug-JIT paths require runtime code generation or external compiler/dynamic-library support, so the project bypasses those paths and dispatches scalar instructions in a Horizon-safe interpreter while reusing the pinned upstream vector arithmetic and vector load/store handlers. The upstream RSP core sources are built without GNU Lightning.

The published Parallel-RSP repository provides an MIT license option as well as an LGPLv3 option. Prefer the MIT-licensed source subset where applicable. GNU Lightning is a separate dependency with its own licensing and host-architecture implications; do not bring it in unless the selected RSP execution path actually requires it.

Reference: https://github.com/libretro/parallel-rsp

The integration lives in `source/rsp.cpp`. It maps the shared word-backed SP DMEM/IMEM, CP0 SP/DPC register pointers, RSP DMA, BREAK/HALT state, and MI SP interrupt into the machine. The CPU scheduler advances the RSP at the initial 2:3 RSP-to-VR4300 clock ratio. This is an initial functional execution path, not yet cycle-accurate or conformance-validated. `tests/test_rsp.cpp` covers scalar arithmetic, branch delay, store-to-DMEM, and task completion.

## Main CPU: VR4300

Adapt the VR4300 and the N64 machine implementation from ares into the standalone machine layer. Preserve architectural behavior while replacing ares framework facilities (thread scheduler, memory abstractions, debugger, node system, and platform callbacks) with the project's own bus, event scheduler, and libnx-facing interfaces.

The first native C interpreter layer is in `source/cpu.c` and `source/cpu.h`. It is a starting point only; it does not yet implement the complete VR4300. The frontend now invokes its HLE boot path and runs it after ROM loading. Continue adapting the full ares CPU semantics, including TLB translation, caches, CP0, CP1/FPU exceptions, and precise branch-delay behavior. Do not switch to CEN64 as the CPU base.

## Machine bus and scheduler

The CPU, RSP, and RDP must share one physical memory model and a coordinated event timeline. The CPU must not call the renderer as if it were a simple framebuffer API: it writes RCP registers and memory, while the RSP/RDP consume commands and raise interrupts asynchronously.

The machine layer will own:

- 4 MiB base RDRAM, with Expansion Pak support as a later requirement.
- Physical address decoding and memory-mapped register access.
- RCP interrupt aggregation and CPU interrupt delivery.
- Device event scheduling and synchronization between CPU, RSP, RDP, VI, and AI.
- Cartridge ROM mapping, PIF/boot behavior, and save-device selection.

The first test build is intended to boot and run a known homebrew/test ROM with CPU, RSP, RDP, controller, audio, video, boot/CIC, timing, and core RCP devices integrated. Save-device emulation and Expansion Pak are explicitly deferred. Do not trigger that first build until the checklist in `docs/first-test-build.md` is complete.

## Remaining devices

- **VI:** display timing, framebuffer selection, and presentation to the Switch display.
- **AI:** AI DMA is queued at submission, PCM is converted from N64 big-endian stereo samples and resampled to the libnx audout rate, and AI completion interrupts are timed against the CPU clock. The path is source-integrated but not yet validated on Switch.
- **PI:** cartridge ROM DMA and later disk/transfer peripherals if required.
- **SI/PIF:** controller polling, serial transfers, boot protocol, and CIC behavior.
- **Save devices:** EEPROM 4K/16K, SRAM, and FlashRAM, selected per cartridge.

These should be modeled behind the machine bus instead of implemented as ad-hoc callbacks in the frontend.

## Test strategy

1. Keep a reproducible devkitA64 NRO build available, but trigger it manually at substantial milestones rather than on every development commit.
2. Add host-side tests for pure components where possible. Tests cover ROM byte-order normalization, RDRAM/cartridge and SP-local-memory bus access, MI interrupt-mask behavior, a basic VR4300 integer instruction sequence, and an RSP scalar task.
3. Add public N64 CPU/RSP conformance ROMs before commercial-game testing.
4. Test RDP conformance independently of full game boot.
5. Add end-to-end boot tests with a small homebrew ROM before expanding compatibility.

## Current implementation boundary

The current code implements the libnx application shell, SD browser, ROM loading/byte-order normalization, aligned base 4 MiB RDRAM, cartridge ROM reads, initial MI/RCP register and DMA models, partial VR4300 execution, HLE boot, Joybus controller status/read, initial ParaLLEl-RSP execution, DPC command collection, and source-level ParaLLEl-RDP/NVK/VI scanout integration. The HLE path bypasses PIF ROM/IPL3 execution and is not cycle-accurate. Full CPU semantics, RSP/RDP conformance, audio output validation and complete peripheral behavior remain outstanding. Save devices and Expansion Pak are deferred for the first test build.


## RSP dependency pin

The selected RSP implementation reference is [libretro/parallel-rsp](https://github.com/libretro/parallel-rsp), pinned in `third_party/parallel-rsp` at `9ab776a2ce28899769c4f911403234cac62fc799`. It is dual-licensed under MIT or LGPLv3; the MIT license is included upstream.

The pinned source is integrated through the MIT-licensed vector arithmetic and vector memory handlers. The upstream JIT and debug-JIT paths are deliberately excluded; the project uses its own scalar instruction dispatcher and machine callbacks.


## RSP task handoff

The machine models the SP PC register at `0x04080000` and records task submission when the CPU clears SP HALT. The pinned ParaLLEl-RSP vector and memory-operation implementations are compiled directly, while a Horizon-safe scalar execution loop dispatches their instruction handlers without GNU Lightning, dynamic shared-library compilation, or runtime code generation. Shared local memory, SP DMA, CP0 handoff, task execution, and SP interrupt completion are connected. RDP command execution is connected separately through DPC collection and the ParaLLEl-RDP backend; both graphics and audio still require build/runtime validation.


## DPC command collection

The machine models DPC START/END/CURRENT/STATUS, RDRAM versus XBUS source selection, start-valid tracking, partial-command retention, and the pinned RDP command-length table. Complete packets are collected from RDRAM or shared SP DMEM/IMEM and submitted to the `CommandProcessor`; SyncFull waits on its GPU timeline before MI DP is raised. The Vulkan path uses a statically linked NVK entry point with Volk function-pointer globals renamed to avoid symbol collisions. The Switch build/runtime has not yet been verified.


## PIF bus timing

CPU accesses to the 64-byte PIF RAM are charged through the shared machine
timeline. A PIF read consumes 3,000 N64 system cycles and a PIF write consumes
3,200 cycles. The charge is applied to both word and byte bus operations, so
device DMA, VI, AI, PI, SI, and RSP events continue to advance while the CPU is
waiting on the PIF bus. SI DMA transfers retain their own transfer timing and
do not pay these CPU bus-access costs.


## Controller connection state

The frontend refreshes each of the four N64 controller connection states from
libnx on every input poll. Disconnects clear the corresponding button and
analog state immediately. Joybus controller status and button-read commands
now return the channel's no-device error when no controller is connected;
connected controllers report the standard no-accessory status.

 
## Rumble Pak

Each connected controller exposes a non-persistent Rumble Pak. Joybus identify
reports the accessory-present bit; accessory reads validate the 5-bit address
checksum and return the Rumble Pak probe signature at 0x8000. Writes to 0xC000
update the motor latch, and accessory data blocks use the N64 CRC-8 polynomial
0x85. The Switch frontend maps the motor latch to native HID vibration devices,
including paired actuators and GameCube ERM controllers. Controller Pak save
storage remains deferred.


Controller Joybus reset command 0xFF now captures the current analog stick
position as its center. Subsequent controller reads report clamped offsets
from that center, matching the controller's origin-calibration behavior.
