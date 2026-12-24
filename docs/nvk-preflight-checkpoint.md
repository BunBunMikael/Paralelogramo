# Implementation checkpoint: HLE boot foundation complete

Checkpoint documentation commit: `46448cce280ff06059bede4bd04fe85a712fe979`. The boot implementation is in the preceding commits `047f4bb215bd1c6673c330d992def687037f1c33` and `4cbea7e4c8af73ad5040e091af34812acfa4ae8b`.

## Completed at this checkpoint

- ROM header entry-point extraction with a safe fallback.
- Initial cartridge code block copy from ROM offset `0x1000` into RDRAM at the physical entry point.
- VR4300 reset and conventional initial boot argument registers.
- Initial SP/DPC reset state; SP remains halted until an RSP task is submitted.
- IPL3 CRC-32 recognition for common CIC-6101/6102/6103/6105/6106 bootcode fingerprints.
- CIC-6105 PIF challenge transformation; non-6105 CICs use the standard nibble-complement challenge path.
- Regression tests added for HLE handoff and challenge processing.

## Explicit scope boundary

This is an HLE handoff, not original PIF ROM or IPL3 emulation. It bypasses the CIC hello/seed serial exchange and IPL2 checksum verification. It does not yet support warm-reset boot, all CIC variants, region-specific details, or every PIF Joybus peripheral. Unknown IPL3 fingerprints are marked unknown and use a 6102-style seed fallback.

The boot API is not yet wired into the Switch frontend. The new regression tests have not been built or run. No NRO build has been triggered.

## Next implementation milestone: NVK

The next focused task is to establish the Switch NVK Vulkan runtime contract before wiring the pinned ParaLLEl-RDP renderer:

1. Determine the actual NVK provider/runtime available to Horizon homebrew and how it is exposed to libvulkan.
2. Add a minimal Vulkan instance/device capability probe in the project, without starting the full emulator build.
3. Check the required Vulkan version, extensions, queue families, compute support, shader capabilities, storage/image formats, synchronization, and memory import/export behavior.
4. Compare the observed capabilities against the exact pinned ParaLLEl-RDP revision.
5. Record concrete incompatibilities and resolve them while retaining NVK and ParaLLEl-RDP.

Do not switch to Deko3D or another renderer. Do not trigger the first emulator test build at this checkpoint.
