# Paralelogramo

A native Nintendo Switch (Horizon OS) Nintendo 64 emulator project centered on the ParaLLEl emulation components.

This repository is intended to become a standalone Switch application. It is **not** a RetroArch core or a Mupen64Plus-based frontend.

## Current status

The project currently has a native Switch application shell and a minimal SD-card browser. The browser can navigate directories, sort entries alphabetically, identify `.z64`, `.n64`, and `.v64` ROM files, and report a selected ROM. Actual game execution is not implemented until the N64 machine core and renderer are integrated.

Every push, pull request, or manual workflow dispatch builds `paralelogramo.nro` in the `devkitpro/devkita64` container and uploads it as the `Paralelogramo-NRO` artifact. The build is still being validated; check the Actions run before treating an artifact as usable.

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

Current controls: D-pad to move, A to open a directory or select a ROM, B to go to the parent directory, X to refresh, and + to exit. ROM selection currently reports that the emulation core is not integrated.

The browser uses libnx's SD filesystem mount and standard directory/stat APIs. It has a bounded in-memory listing to keep frontend memory use predictable.

## Emulator architecture

ParaLLEl-RDP is the N64 Reality Display Processor implementation. ParaLLEl-RSP is a Reality Signal Processor implementation; neither is the N64's main VR4300 CPU core. A complete emulator still needs the main CPU, memory/bus, audio, input/peripheral handling, timing, and save-memory behavior.

The standalone ParaLLEl-RDP codebase is the preferred graphics starting point. We will first evaluate its established Vulkan renderer against the native Horizon environment. Deko3D remains a valid alternative if the Vulkan path proves impractical on Switch; we will choose based on a working implementation rather than API preference.

ParaLLEl-RSP will be evaluated as the N64 Reality Signal Processor implementation. A separate main VR4300 CPU core and the remaining N64 machine components are still required. Their source and integration boundaries will be selected specifically for this project; no existing Switch emulator frontend is being used as the base.

No emulation component is claimed to be Switch-compatible until it has been integrated and built for the Horizon target.

## Build

The GitHub Actions workflow uses:

- `devkitpro/devkita64:latest`
- `switchbrew/libnx`, built and installed in the job
- The repository Makefile, following the standard libnx application template

Run the **Build Paralelogramo** workflow from the repository's Actions tab. Download the `Paralelogramo-NRO` artifact and place `paralelogramo.nro` on the SD card to test the frontend.

## Upstream references

- [ParaLLEl-RDP](https://github.com/Themaister/parallel-rdp)
- [ParaLLEl-RDP standalone codebase](https://github.com/Themaister/parallel-rdp-standalone)
- [Switchbrew libnx](https://github.com/switchbrew/libnx)
- [Switch examples](https://github.com/switchbrew/switch-examples)
