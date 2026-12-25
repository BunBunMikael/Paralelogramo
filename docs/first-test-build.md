# First test build acceptance checklist

The first NRO intended for actual game testing is a functional integration milestone. CPU, RSP, RDP/NVK, audio, and device paths must be implemented and the host-side regression suite updated before the first full acceptance build. Build verification should be batched at this milestone rather than run after small commits.

## Explicitly deferred

- Cartridge save-device emulation (EEPROM, SRAM, FlashRAM).
- Expansion Pak / 8 MiB RDRAM mode.

## Required for the first test build

- [ ] **VR4300:** complete ares-derived CPU behavior needed for boot and game execution: integer ISA, CP0, TLB, caches, precise exceptions/branch-delay behavior, full COP1/FPU arithmetic and conversion semantics, and interrupt handling. Current progress includes partial integer execution, basic TLB operations, BD/EPC exception tracking, Status.FR-aware FPR pair mapping, and initial COP1 arithmetic, conversion, rounding, and comparison operations. Precise FPU exception flags/traps and broader conformance remain.
- [x] **Boot path (HLE foundation):** header entry-point handoff, first cartridge code block copy, initial CPU boot registers, common IPL3 CRC-based CIC identification, CIC-specific cartridge checksum calculation and validation, CIC seed initialization, and CIC-6105 PIF challenge transform are implemented. This bypasses original PIF ROM/IPL3 execution; unknown CICs use a 6102-style fallback without checksum validation. It is frontend-integrated and executes after ROM load; it is not build- or hardware-verified.
- [x] **RSP (initial integration):** the pinned ParaLLEl-RSP vector/memory handlers are compiled with a native Horizon-safe scalar interpreter; SP local memories, CP0 registers, DMA, task submission, BREAK/HALT and SP interrupt completion are connected. Remaining work includes timing accuracy, broader conformance, and validating the ARM NEON build on target.
- [ ] **RDP:** DPC collection now handles RDRAM/XBUS streams, partial commands, and SyncFull. Packets enter ParaLLEl-RDP; SyncFull waits on the GPU timeline before DP interrupt delivery, and VI registers feed the renderer. Switch build/runtime validation and conformance remain.
- [ ] **NVK:** demonstrate that the selected NVK runtime exposes every Vulkan feature required by the pinned ParaLLEl-RDP build; resolve any compatibility gaps without changing renderer/backend direction.
- [ ] **Memory/bus:** complete the ares-derived RDRAM, RI, MI, SP, DP, VI, AI, PI and SI register behavior, including correct endian, address aliases and DMA semantics. PI cartridge reads now use a domain-timed DMA engine with busy/error/interrupt status. SI PIF transfers now occupy the SI timeline, execute Joybus/PIF processing on completion, and latch the SI interrupt. SP DMA requests use a two-entry queue and complete on the shared RCP timeline with local-memory bank wrapping and row skip semantics. Writable save-device targets remain deferred.
- [ ] **Controller/PIF:** Joybus controller status/read, controller hotplug, and a non-persistent Rumble Pak protocol are implemented; Switch HID vibration output is wired for supported controller styles. Controller Pak save storage and other accessory protocols remain deferred.
- [ ] **Video:** VI timing, ParaLLEl-RDP scanout, and libnx framebuffer presentation are wired in source; build/runtime validation and correct field/format behavior remain.
- [ ] **Audio:** AI DMA submission now feeds a PCM16 stereo resampler and libnx audout; DMA completion timing uses the NTSC/PAL AI clock against the VR4300 clock. Build/runtime validation and long-run underrun testing remain.
- [ ] **Scheduler:** coordinate VR4300, RSP, RDP, VI and AI timing and interrupts; no synchronous placeholder timing where device ordering matters.
- [ ] **Frontend:** loading a ROM must enter emulation; display rendered output; route input/audio; provide a reliable exit back to the browser.
- [ ] **Validation:** host tests for CPU/bus/PIF/device behavior, RSP and RDP conformance checks, and a known homebrew ROM boot/run test plan.

## Current progress snapshot

Implemented foundations: SD browser, ROM loader and byte-order normalization, base 4 MiB RDRAM, cartridge reads, preliminary MI/SP/DP/VI/AI/PI/SI register/DMA models, DPC command collection with partial packet retention and SyncFull interrupts, and initial RI/RDRAM register access, partial VR4300 integer interpreter with initial 32-entry TLB translation and CP0 TLB operations, branch-delay-aware BD/EPC exception entry, FR-aware COP1 transfers plus initial arithmetic/conversions/comparisons, HLE boot bypass with common IPL3 CIC identification and CIC-6105 PIF challenge handling, basic Joybus controller status/read with separate parse/execute phases and Switch controller mapping, and initial ParaLLEl-RSP vector/memory integration with a scalar execution loop, shared SP memories, DMA, task submission, and interrupt completion.

Not yet a validated functional emulator: the HLE bypass does not execute or validate the original PIF ROM/IPL3 sequence; CPU/TLB/FPU/cache behavior remains incomplete, including precise FPU exceptions and full CP0/cache semantics; ParaLLEl-RSP still needs conformance/timing validation; ParaLLEl-RDP/NVK and VI scanout are wired in source but not build- or hardware-validated; AI DMA PCM output and resampling are wired in source but not build- or hardware-validated. The first test build is therefore not ready.


### Shared VR4300/RSP execution timeline

SP task execution is driven exclusively by the machine cycle scheduler at
the RSP's two-thirds CPU clock ratio. SP_STATUS task submission is consumed
during normal emulation time, including while the VR4300 is in WAIT. Fractional
clock phase is retained between scheduler slices; there is no second RSP clock
in the frontend instruction loop. A host regression case covers task submission
and BREAK completion through the shared timeline.


The RDP frontend now uses double-buffered asynchronous VI scanout readback. A completed transfer is fence-waited and copied from Granite's host-visible buffer while the next frame's scanout is queued into the other buffer. The presented image is the most recently completed readback, so initial output may take one frame to appear.
