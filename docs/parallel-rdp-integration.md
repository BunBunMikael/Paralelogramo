# ParaLLEl-RDP integration

## Pinned source

Paralelogramo tracks the same ParaLLEl-RDP revision that is vendored by ares:

- Upstream: https://github.com/Themaister/parallel-rdp
- Pinned commit: `1cecd042b2619bc505c12bfdc713808386f2b54d`
- ares integration reference: https://github.com/ares-emulator/ares/tree/master/ares/n64/vulkan

The dependency is a Git submodule at `third_party/parallel-rdp`. Keep it pinned until the Switch integration is stable; do not silently advance it to upstream HEAD.

## What is being reused

The ares integration confirms the intended contract:

1. Give `RDP::CommandProcessor` access to the N64 RDRAM allocation.
2. Collect DPC command words from either RDRAM or RSP DMEM (XBUS mode).
3. Preserve partial commands between submissions.
4. Enqueue complete commands in order.
5. Treat `SyncFull` as a synchronization point and wait for the renderer timeline before raising the DP interrupt.
6. Feed VI register writes into ParaLLEl-RDP and use its scanout path for display output.

This is the integration pattern to adapt. We are not importing ares's N64 core, scheduler, CPU, or frontend.

## Switch graphics backend

The pinned renderer is a Vulkan compute implementation. Its documented requirements include Vulkan 1.1, 8-bit and 16-bit storage support, and (for the direct-RDRAM integration path) `VK_EXT_external_memory_host`. The extension has a staging-buffer fallback in upstream versions, but that changes the memory-sharing/performance model.

Do not assume that a native Horizon/libnx application has a usable Vulkan 1.1 implementation. Before wiring this dependency into the NRO link, establish whether the Switch runtime and available driver expose the required Vulkan API and shader features. If they do not, keep the RDP frontend contract and evaluate a Deko3D backend for the same ParaLLEl-RDP RDP implementation. Do not replace the RDP implementation with a different renderer merely because the Vulkan backend is unavailable.

## Current integration status

- Source revision pinned to the ares-tested commit.
- ares's DPC queueing, command-boundary, XBUS, SyncFull, VI register, and scanout logic documented as the adapter reference.
- No renderer is initialized or linked yet. The intended Switch Vulkan provider is NVK; its feature compatibility with this pinned renderer has not yet been established.
- The current machine still lacks DPC registers, RDP DMA/XBUS command collection, VI registers/timing, and a scheduler. Those interfaces must exist before the renderer can be meaningfully connected.
- No Switch build or runtime test has been run for this dependency.


## Parallel-RSP source pin

The RSP implementation reference is pinned at `third_party/parallel-rsp`, upstream commit `9ab776a2ce28899769c4f911403234cac62fc799`. Its MIT license option is available. It is not compiled into the NRO yet: the upstream default CMake target brings in JIT/Lightning infrastructure, which must be separated from the portable RSP execution and vector code before Switch integration.
