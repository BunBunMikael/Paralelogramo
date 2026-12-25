# PIF/CIC HLE boot path

## Purpose

The first integration path avoids depending on copyrighted PIF ROM images and avoids executing the IPL3 boot program. It performs a high-level handoff to the cartridge entry point so the CPU/RCP integration can be brought up without distributing firmware.

## Current behavior

- Reads the cartridge entry point from header offset `0x08`; invalid/non-KSEG entry points fall back to `0x80000400`.
- Copies up to 4 KiB from cartridge offset `0x1000` to the physical RDRAM address corresponding to that entry point.
- Resets the VR4300 and initializes the conventional boot argument registers (`a0-a3`, `sp`, and `ra`).
- Initializes the PIF RAM state, marks PIF ROM lockout/reset as complete, and leaves the SP halted until an RSP task is submitted.
- Computes the CRC-32 of IPL3 bytes `0x40..0xFFF` and recognizes common CIC-6101/6102/6103/6105/6106 fingerprints and seeds.
- Handles the CIC-6105 challenge transform in the PIF RAM data window. Other recognized/unknown CIC models currently use the non-6105 nibble-complement transform.

## Deliberate limitations

This is a boot HLE, not a replacement PIF ROM or a full IPL3 emulator. It does not reproduce the CIC hello/seed serial protocol, validate the IPL2 checksum, implement warm-reset/NMI boot, or reproduce every CIC variant and region-specific behavior. Unknown IPL3 CRCs are labeled unknown and use the 6102-style seed fallback; this is compatibility fallback, not positive identification.

The HLE entry point is exposed as `n64_cpu_boot_hle()` but is not yet called by the Switch frontend. The ROM-information screen remains the current UI. This path has not been compiled or run yet; host regression tests have been added for its handoff and challenge behavior.


## CIC/PIF boot state

The HLE handoff seeds PIF RAM bytes 0x26 and 0x27 from the detected CIC seed.
The first retired VR4300 instruction transitions the PIF boot state from
HLE-ready to running. CIC-6105 challenge processing emits the 28-nibble
response, clears the two status bytes preceding the challenge window, and
zeroes the unused final response byte. The known CIC-7102 IPL3 fingerprint is
recognized as sharing the CIC-6102 seed and behavior.


## Cartridge boot checksum

For recognized CIC-6101/6102/6103/6105/6106 families, machine initialization
calculates the IPL3-specific cartridge checksum over the 1 MiB game-code
window. Short ROM images are zero-padded for this calculation. The calculated
CRC1/CRC2 values and header-match status are retained in machine state; this
recognized CIC checksum mismatches prevent HLE handoff, matching the
cartridge boot check; unknown CICs retain the fallback path without validation.
