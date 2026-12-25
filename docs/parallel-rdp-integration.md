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

The selected target is ParaLLEl-RDP running through the pinned Mesa Switch NVK provider. Its loaderless static Vulkan archive is built from `danfromtico/mesa-switch` commit `d952058cfe717439c685856a4931bfa1f3e1e3f7`. The NRO links `libvulkan.a` directly; it does not expect a Horizon system Vulkan loader or ICD. The exact ParaLLEl-RDP hard requirements and the in-project capability probe are recorded in [nvk-preflight-checkpoint.md](nvk-preflight-checkpoint.md). External host memory and subgroup acceleration are optional fallback paths.

## Current integration status

- Source revision pinned to the ares-tested commit.
- ares's DPC queueing, command-boundary, XBUS, SyncFull, VI register, and scanout logic documented as the adapter reference.
- Mesa Switch/NVK source is pinned in the build workflow and built as a static loaderless Vulkan provider.
- The application includes a Vulkan physical-device capability probe.
- The actual Switch-reported NVK capabilities have not yet been collected.
- Granite's Vulkan device layer and ParaLLEl-RDP `CommandProcessor` are included in the NRO source/link configuration, with a static Volk symbol-renaming shim for the NVK archive.
- The machine now has DPC registers, RDRAM/XBUS command collection, partial-command retention, SyncFull timeline waits, VI register forwarding, and synchronous scanout presentation.
- No Switch build or runtime test has been run for this dependency.


## Parallel-RSP source pin

The RSP implementation reference is pinned at `third_party/parallel-rsp`, upstream commit `9ab776a2ce28899769c4f911403234cac62fc799`. The MIT-licensed vector and memory handlers are compiled into the NRO source set; the upstream JIT/Lightning infrastructure is excluded in favor of the project scalar instruction dispatcher.


## VI scanout behavior

The synchronous scanout path passes the VI field-select bit to ParaLLEl-RDP and enables persistent-frame behavior for invalid/degenerate VI input. H_START and X_SCALE are captured at VI half-line boundaries and replayed through ParaLLEl-RDP's per-scanline register interface before scanout, preserving raster changes instead of collapsing each field to the final register values. This preserves the last valid image while software is programming VI timing or switching display modes. Deinterlacing uses ParaLLEl-RDP's field-aware upscale path rather than weaving stale fields together. This remains a synchronous readback path; asynchronous scanout is still future integration work.


### Asynchronous VI readback

The Switch wrapper uses two ParaLLEl-RDP `VIScanoutBuffer` allocations. Each frame it harvests the previous transfer through its fence and host mapping, then queues the next scanout into the other buffer. This removes the per-frame synchronous `scanout_sync()` wait from the frontend path and overlaps GPU scanout transfer with subsequent emulation/render work. The frontend receives the latest completed frame (one transfer of latency).
