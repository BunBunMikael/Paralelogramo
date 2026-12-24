# ParaLLEl-RDP integration

## Pinned source

Paralelogramo tracks the ParaLLEl-RDP revision vendored by ares:

- Upstream: https://github.com/Themaister/parallel-rdp
- Pinned commit: `1cecd042b2619bc505c12bfdc713808386f2b54d`
- ares integration reference: https://github.com/ares-emulator/ares/tree/master/ares/n64/vulkan

The dependency is a Git submodule at `third_party/parallel-rdp`. Keep it pinned until the Switch integration is stable.

## Integration contract

1. Give `RDP::CommandProcessor` access to the N64 RDRAM allocation.
2. Collect DPC command words from RDRAM or RSP DMEM (XBUS mode).
3. Preserve partial commands between submissions.
4. Enqueue complete commands in order.
5. Treat SyncFull as a synchronization point and wait for the renderer timeline before raising the DP interrupt.
6. Forward VI register writes and use ParaLLEl-RDP scanout.

This is the adapter pattern to port from ares. Do not import ares's N64 CPU, scheduler, or frontend.

## Switch NVK target

The intended backend is the project's **NVK Switch Vulkan implementation**. The task is to establish feature compatibility for the pinned ParaLLEl-RDP revision, not to assume Vulkan is unavailable on Horizon.

Audit these requirements against the actual NVK implementation and runtime:

- Vulkan API version and compute pipeline support.
- Required 8-bit and 16-bit storage features/formats.
- Descriptor indexing and shader capabilities used by this pinned revision.
- Timeline semaphore or equivalent synchronization support used by the renderer.
- Buffer allocation, device-local memory, and CPU/GPU visibility rules.
- `VK_EXT_external_memory_host` availability; if absent, confirm whether the upstream staging-buffer path is usable and acceptable.

Do not substitute another RDP implementation or start a Deko3D rewrite as a first response to a missing optional extension. First identify the exact unsupported requirement and determine whether ParaLLEl-RDP has a supported fallback.

## Current integration status

- Source revision pinned to the ares-vendored commit.
- Preliminary SP, DPC, VI, PI, AI, and SI register models now exist in the machine bus.
- SP local-memory DMA, PI cartridge-to-RDRAM DMA, and SI/PIF 64-byte DMA are modeled.
- DPC command collection/submission, SyncFull renderer synchronization, VI timing/scanout, and Vulkan device initialization are not implemented.
