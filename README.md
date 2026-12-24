# Paralelogramo

A native Nintendo Switch (Horizon OS) Nintendo 64 emulator project centered on the ParaLLEl emulation components.

This repository is intended to become a standalone Switch application. It is **not** a RetroArch core or a Mupen64Plus-based frontend.

## Current status

The first milestone is deliberately small: establish a reproducible devkitA64 GitHub Actions build and produce a valid homebrew NRO. The current executable is only a build-system smoke test; it does not emulate games yet.

Every push, pull request, or manual workflow dispatch builds `paralelogramo.nro` in the official `devkitpro/devkita64` container and uploads it as the `Paralelogramo-NRO` artifact.

## Intended application

The initial frontend will stay minimal:

- Browse the SD card from `/`.
- Navigate directories and show a plain, alphabetically sorted filename list.
- Recognize `.z64`, `.n64`, and `.v64` ROMs.
- Launch the selected ROM and return to the browser when emulation exits.
- Keep the browser inactive while a game is running.
- Provide basic save/configuration handling.

## Emulator architecture notes

ParaLLEl-RDP is the N64 Reality Display Processor implementation. ParaLLEl-RSP is a Reality Signal Processor implementation; neither is the N64's main VR4300 CPU core. A complete emulator still needs the main CPU, memory/bus, audio, input/peripheral handling, timing, and save-memory behavior.

The standalone ParaLLEl-RDP codebase is the preferred graphics starting point. Its Vulkan requirement now has a credible native-Horizon route: [Mesa Switch](https://github.com/danfromtico/mesa-switch) provides a loaderless NVK Vulkan driver for the Tegra X1, linked statically into the homebrew executable. The separate [NXVK project](https://github.com/PalindromicBreadLoaf/nxvk) documents Vulkan 1.4 support and lists the 8-bit/16-bit storage extensions ParaLLEl-RDP requires.

One important extension difference is already accounted for in ParaLLEl-RDP itself: NXVK's published extension list does not include `VK_EXT_external_memory_host`, but the RDP implementation detects that absence and falls back to a slower staging-buffer path. That is a performance concern to measure on Switch, not an automatic blocker. The exact RDP code path still needs a Switch build and on-device validation.

Ares is being evaluated as a possible source of the complete N64 machine implementation (VR4300 CPU, RSP, memory and peripherals) because its N64 core already integrates ParaLLEl-RDP. This is not a Mupen64Plus dependency. The choice of whether to use Ares's own RSP implementation or separately integrate ParaLLEl-RSP remains open until the component boundaries and licensing are checked.

No emulation component is claimed to be Switch-compatible until it has been integrated and built for the Horizon target.

## Build

The GitHub Actions workflow uses:

- `devkitpro/devkita64:latest`
- `switchbrew/libnx`, built and installed in the job
- The repository Makefile, following the standard libnx application template

Run the **Build Paralelogramo** workflow from the repository's Actions tab. Download the `Paralelogramo-NRO` artifact and place `paralelogramo.nro` on the SD card to test the initial shell.

## Upstream references

- [ParaLLEl-RDP](https://github.com/Themaister/parallel-rdp)
- [ParaLLEl-RDP standalone codebase](https://github.com/Themaister/parallel-rdp-standalone)
- [Switchbrew libnx](https://github.com/switchbrew/libnx)
- [Switch examples](https://github.com/switchbrew/switch-examples)
