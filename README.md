# Paralelogramo

A native Nintendo Switch (Horizon OS) Nintendo 64 emulator project centered on the ParaLLEl emulation components.

This repository is intended to become a standalone Switch application. It is **not** a RetroArch core or a Mupen64Plus-based frontend.

## Current status

The project currently has a native Switch application shell, an SD-card browser, a ROM loader, an evolving N64 machine-memory layer, and a frontend-connected VR4300 execution loop. The browser recognizes `.z64`, `.n64`, and `.v64` ROMs; the loader normalizes them to canonical big-endian order. The portable VR4300 interpreter now covers the core 64-bit integer path, branch-delay-aware exceptions, a paired-page TLB, Count/Compare timing, MIPS trap instructions, unaligned 32/64-bit loads and stores, LL/SC with RDRAM write-version invalidation, FR-aware FPR access, and initial single/double COP1 arithmetic, conversions, rounding, and comparisons. A high-level boot entry point now bypasses PIF ROM/IPL3 execution, identifies common CIC variants from the IPL3 CRC, initializes CPU boot registers, and copies the first cartridge code block to the header entry point. PIF Joybus controller status/read and the CIC-6105 challenge transform are modeled. ParaLLEl-RSP's vector and local-memory handlers are integrated with a standalone Horizon-safe scalar instruction loop. It shares word-backed SP DMEM/IMEM directly with the machine bus, routes RSP MFC0/MTC0 through the same MMIO path as the CPU, and runs at the initial 2:3 RSP-to-VR4300 clock ratio. SP semaphore read-to-set/write-clear behavior is modeled; SP DMA uses 24-bit RDRAM addresses, 8-byte transfer alignment, and 4 KiB DMEM/IMEM bank-boundary clipping. Regression cases have been added for scalar tasks, branch-delay behavior, CP0 DMA, semaphore handoff, HI/LO arithmetic, COP2 transfers, vector arithmetic, and vector DMEM loads/stores. The Horizon target and hardware integration remain unvalidated. This is an HLE bring-up path, not cycle-accurate PIF ROM or IPL3 execution; unknown CICs use a conservative 6102-style seed fallback. The frontend now invokes the HLE boot path and runs the VR4300 interpreter after a ROM is loaded. Precise FPU exception behavior, complete CP0/cache semantics, broader RSP conformance, and full RCP device timing remain incomplete. ParaLLEl-RDP/NVK command execution, VI scanout, and AI DMA PCM output through libnx audout are wired in source but have not been build- or hardware-validated.

The NVK preflight now has a real Horizon Vulkan provider target: [danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch), pinned in the workflow to commit `d952058cfe717439c685856a4931bfa1f3e1e3f7`. It builds a loaderless static `libvulkan.a` for Switch and is linked into the NRO. The app runs a physical-device capability probe at startup. ParaLLEl-RDP's `CommandProcessor` is now linked against Granite and the pinned NVK static provider; DPC RDRAM/XBUS command collection, partial-command retention, SyncFull timeline waits, VI register forwarding, synchronous scanout, and Switch framebuffer presentation are wired. The static Volk function pointers are renamed to avoid symbol collisions with the statically linked Vulkan entry points. This is source integration only: no Switch build or runtime validation has been performed. The manual workflow builds the pinned provider first, then the NRO.

## Frontend

The frontend is deliberately minimal:

- Browse the SD card from `/`.
- Navigate directories with the D-pad and A/B.
- Show a plain, alphabetically sorted filename list; no cover art or metadata scraping.
- Recognize `.z64`, `.n64`, and `.v64` ROMs.
- Refresh the current directory with X.
- Keep the browser as a separate application state from emulation.
- Return to the browser when the emulation core exits.
- Add basic save/configuration handling through the emulator core.

Current controls: D-pad to move, A to open a directory or load a ROM, B to go to the parent directory (or unload a loaded ROM and return), X to refresh, and + to exit. When the NVK/ParaLLEl-RDP backend initializes, the frontend requests synchronous VI scanout and presents the returned RGBA frame through the libnx framebuffer. If renderer initialization fails, it retains the diagnostic ROM screen. This display path is not yet build- or hardware-verified.

The browser uses libnx's SD filesystem mount and standard directory/stat APIs. It has a bounded in-memory listing to keep frontend memory use predictable. ROM loading currently accepts files up to 64 MiB and requires a valid N64 magic header and 4-byte-aligned image size. The machine layer currently allocates 4 MiB of RDRAM and provides big-endian bus access to RDRAM and cartridge ROM. The initial MI block implements mode/version/interrupt/mask registers and RCP interrupt-mask aggregation. SP PC, task submission, DMA, CP0 register access, and interrupt completion are connected to the ParaLLEl-RSP vector/memory handlers and a standalone scalar interpreter. The VR4300 interpreter remains partial and unvalidated. It now includes the paired-page TLB, Count/Compare timer, 64-bit branch and trap comparisons, unaligned 64-bit load/store operations, and LL/SC reservation invalidation for CPU and RCP DMA writes. COP1 has initial single/double arithmetic and conversion support, but precise FPU exception behavior, cache semantics, and remaining CP0 edge cases are incomplete. PIF RAM handles standard controller status and button-read Joybus packets using separate descriptor-parse and device-execution phases, including SI-DMA and direct PIF-RAM command submission; Switch buttons and analog sticks are mapped into controller 1. The CIC challenge transform and HLE boot path remain unvalidated, as do broader RSP conformance and RDP/NVK/audio hardware integration.

## Emulator architecture

ParaLLEl-RDP is the N64 Reality Display Processor implementation. ParaLLEl-RSP is the Reality Signal Processor implementation; the VR4300 interpreter is the separate main CPU core. The remaining work is to finish and validate the CPU/RCP edge cases, device timing, audio/video presentation, controller peripherals, and save-memory behavior.

ParaLLEl-RDP remains the selected graphics implementation, with NVK as the intended Vulkan provider on Switch. Compatibility with the pinned ParaLLEl-RDP revision must be validated and any gaps handled in the NVK-facing integration; do not substitute another renderer or Deko3D.

ParaLLEl-RSP is integrated through a Horizon-safe scalar interpreter with upstream vector handlers. The VR4300 CPU core and initial machine devices are present, but both require conformance testing and the RCP device models still need completion. No existing Switch emulator frontend is being used as the base.

No emulation component is claimed to be Switch-compatible until it has been integrated and built for the Horizon target.

## Host-side tests

Portable host tests cover ROM byte-order normalization, RDRAM/cartridge and SP-local-memory bus access, MI interrupt-mask behavior, VR4300 integer/COP1 execution, TLB translation, 32/64-bit unaligned accesses, 64-bit branches/traps, Count/Compare timing, LL/SC invalidation by CPU stores and SP DMA, branch-delay exceptions, Joybus phase ordering, RSP scalar task/branch-delay execution, SP DMA, HI/LO arithmetic, vector VADD and LQV/SQV memory round trips, DPC SyncFull and partial-command retention, NTSC/PAL VI half-line timing, and AI DMA duration/completion. Run them with `make -C tests test` on a development host. The expanded host suite passes on `main` at commit `87a3d533fa0d5234371c145f3e0f282d3d929f02`. The host RDP stubs validate DPC collection and timing logic only; they do not validate Granite, NVK, or Switch presentation.

## Build

The GitHub Actions workflow uses:

- `devkitpro/devkita64:latest`
- `switchbrew/libnx`, built and installed in the job
- The repository Makefile, following the standard libnx application template

Run the **Build Paralelogramo** workflow from the repository's Actions tab. Download the `Paralelogramo-NRO` artifact and place `paralelogramo.nro` on the SD card to test the frontend.

## Upstream references

- [ParaLLEl-RDP](https://github.com/Themaister/parallel-rdp)
- [Mesa Switch / NVK](https://github.com/danfromtico/mesa-switch)
- [ParaLLEl-RDP standalone codebase](https://github.com/Themaister/parallel-rdp-standalone)
- [Switchbrew libnx](https://github.com/switchbrew/libnx)
- [Switch examples](https://github.com/switchbrew/switch-examples)
