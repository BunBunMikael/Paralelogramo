# First test build acceptance checklist

The first NRO intended for actual game testing is a functional integration milestone, not the current ROM-information placeholder. Do not start the first test build until every required item below is implemented and the host-side regression suite is updated. Build verification should be batched at this milestone rather than run after small commits.

## Explicitly deferred

- Cartridge save-device emulation (EEPROM, SRAM, FlashRAM).
- Expansion Pak / 8 MiB RDRAM mode.

## Required for the first test build

- [ ] **VR4300:** complete ares-derived CPU behavior needed for boot and game execution: integer ISA, CP0, TLB, caches, exceptions, branch-delay precision, COP1/FPU and interrupt handling.
- [ ] **Boot path:** PIF boot ROM behavior or a validated HLE boot path; CIC identification/challenge and IPL3 handoff; initialize CPU/RSP state and cartridge boot registers correctly.
- [ ] **RSP:** integrate ParaLLEl-RSP with the N64 SP state, DMEM/IMEM, DMA, CP0 register callbacks, interrupt/break behavior and a Switch-compatible execution-memory strategy.
- [ ] **RDP:** integrate the pinned ParaLLEl-RDP command processor; DPC RDRAM/XBUS collection, partial command retention, command ordering, SyncFull timeline/DP interrupt, and VI register feed.
- [ ] **NVK:** demonstrate that the selected NVK runtime exposes every Vulkan feature required by the pinned ParaLLEl-RDP build; resolve any compatibility gaps without changing renderer/backend direction.
- [ ] **Memory/bus:** complete the ares-derived RDRAM, RI, MI, SP, DP, VI, AI, PI and SI register behavior, including correct endian, address aliases and DMA semantics.
- [ ] **Controller/PIF:** complete Joybus packet parsing for controller status/read and expected boot-time PIF behavior; map Switch controls and analog input.
- [ ] **Video:** VI timing and framebuffer/scanout integration from ParaLLEl-RDP into the Switch display path.
- [ ] **Audio:** AI DMA consumption, N64 sample-rate/timing behavior, and libnx audio output.
- [ ] **Scheduler:** coordinate VR4300, RSP, RDP, VI and AI timing and interrupts; no synchronous placeholder timing where device ordering matters.
- [ ] **Frontend:** loading a ROM must enter emulation; display rendered output; route input/audio; provide a reliable exit back to the browser.
- [ ] **Validation:** host tests for CPU/bus/PIF/device behavior, RSP and RDP conformance checks, and a known homebrew ROM boot/run test plan.

## Current progress snapshot

Implemented foundations: SD browser, ROM loader and byte-order normalization, base 4 MiB RDRAM, cartridge reads, preliminary MI/SP/DP/VI/AI/PI/SI register/DMA models and initial RI/RDRAM register access, partial VR4300 integer interpreter with initial 32-entry TLB translation and CP0 TLB operations, HLE boot bypass with IPL3 CIC identification and PIF challenge handling, basic Joybus controller status/read, and Switch controller mapping.

Not yet a bootable emulator: the VR4300 is not connected to the frontend; PIF/CIC boot is absent; CPU/TLB/FPU/cache behavior is incomplete; ParaLLEl-RSP and ParaLLEl-RDP are not integrated; NVK compatibility is not validated; VI scanout and audio playback are absent. The first test build is therefore not ready.
