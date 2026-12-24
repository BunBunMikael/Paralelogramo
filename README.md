# Paralelogramo

A native Nintendo Switch (Horizon OS) Nintendo 64 emulator project centered on the ParaLLEl emulation components.

This repository is intended to become a standalone Switch application. It is **not** a RetroArch core or a Mupen64Plus-based frontend.

## Current status

The project currently has a native Switch application shell, an SD-card browser, a ROM loader, an evolving N64 machine-memory layer, and a frontend-connected VR4300 execution loop. The browser recognizes `.z64`, `.n64`, and `.v64` ROMs; the loader normalizes them to canonical big-endian order. The portable VR4300 interpreter includes a partial integer ISA, initial CP0/TLB support, branch-delay-aware exception entry (`Cause.BD`/`EPC`), FR-aware FPR access, and initial COP1 single/double arithmetic, square root, sign operations, conversions, rounding, and condition-code comparisons. A high-level boot entry point now bypasses PIF ROM/IPL3 execution, identifies common CIC variants from the IPL3 CRC, initializes CPU boot registers, and copies the first cartridge code block to the header entry point. PIF Joybus controller status/read and the CIC-6105 challenge transform are modeled. ParaLLEl-RSP's vector and local-memory handlers are integrated with a standalone Horizon-safe scalar instruction loop. It shares word-backed SP DMEM/IMEM directly with the machine bus, performs SP DMA and CP0 handoff, and runs at the initial 2:3 RSP-to-VR4300 clock ratio; the host suite now includes a task/branch-delay regression test, but the integration has not yet been run. This is an HLE bring-up path, not cycle-accurate PIF ROM or IPL3 execution; unknown CICs use a conservative 6102-style seed fallback. The frontend now invokes the HLE boot path and runs the VR4300 interpreter after a ROM is loaded. Precise FPU exception behavior, complete CP0/cache semantics, broader RSP conformance and timing, ParaLLEl-RDP/NVK command execution and VI scanout are wired but not build- or hardware-validated; AI DMA PCM output and resampling through libnx audout are now wired in source; audio still needs build/runtime validation, as does the broader device integration.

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

The browser uses libnx's SD filesystem mount and standard directory/stat APIs. It has a bounded in-memory listing to keep frontend memory use predictable. ROM loading currently accepts files up to 64 MiB and requires a valid N64 magic header and 4-byte-aligned image size. The machine layer currently allocates 4 MiB of RDRAM and provides big-endian bus access to RDRAM and cartridge ROM. The initial MI block implements mode/version/interrupt/mask registers and RCP interrupt-mask aggregation. SP PC, task submission, DMA, CP0 register access, and interrupt completion are connected to the ParaLLEl-RSP vector/memory handlers and a standalone scalar interpreter. The VR4300 interpreter is a partial, unvalidated execution foundation with branch-delay exception state and initial COP1 arithmetic/conversion support; precise FPU exception behavior, cache behavior, and complete CP0 semantics are not implemented. PIF RAM handles standard controller status and button-read Joybus packets using separate descriptor-parse and device-execution phases, including SI-DMA and direct PIF-RAM command submission; Switch buttons and analog sticks are mapped into controller 1. The CIC challenge transform and initial TLB support are present but remain incomplete and unvalidated; precise FPU exceptions, broader RSP conformance, RDP/NVK and audio hardware validation remain outstanding.

## Emulator architecture

ParaLLEl-RDP is the N64 Reality Display Processor implementation. ParaLLEl-RSP is a Reality Signal Processor implementation; neither is the N64's main VR4300 CPU core. A complete emulator still needs the main CPU, memory/bus, audio, input/peripheral handling, timing, and save-memory behavior.

ParaLLEl-RDP remains the selected graphics implementation, with NVK as the intended Vulkan provider on Switch. Compatibility with the pinned ParaLLEl-RDP revision must be validated and any gaps handled in the NVK-facing integration; do not substitute another renderer or Deko3D.

ParaLLEl-RSP is the selected N64 Reality Signal Processor implementation and is initially integrated through a Horizon-safe scalar interpreter with upstream vector handlers. A separate main VR4300 CPU core and the remaining N64 machine components are still required. No existing Switch emulator frontend is being used as the base.

No emulation component is claimed to be Switch-compatible until it has been integrated and built for the Horizon target.

## Host-side tests

Portable host tests cover ROM byte-order normalization, RDRAM/cartridge and SP-local-memory bus access, MI interrupt-mask behavior, VR4300 integer/COP1 execution, TLB translation, unaligned accesses, branch-delay exceptions, Joybus phase ordering, RSP task execution, DPC SyncFull and partial-command retention, VI line/interrupt timing, and AI DMA duration/completion. Run them with `make -C tests test` on a development host. The expanded suite has not yet been run.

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
