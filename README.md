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

ParaLLEl-RDP is the N64 Reality Display Processor implementation. ParaLLEl-RSP is a Reality Signal Processor implementation. Neither is the N64's main VR4300 CPU core, and the two components alone do not constitute a complete N64 emulator. A standalone machine implementation still needs the main CPU, memory/bus, audio, input/peripheral handling, timing, and save-memory behavior.

The standalone ParaLLEl-RDP codebase is the preferred graphics starting point. Its Vulkan requirements are a major platform-integration question on Horizon OS: a Switch-native graphics API is not automatically a Vulkan implementation, and replacing the graphics backend would be a substantive port rather than a build-flag change.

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
