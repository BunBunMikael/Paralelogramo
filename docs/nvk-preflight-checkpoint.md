# NVK / ParaLLEl-RDP preflight checkpoint

## Provider selected and pinned

The Switch homebrew target uses [danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch), a Mesa Horizon port with a loaderless NVK Vulkan implementation for the Tegra X1 GM20B. The workflow pins source commit `d952058cfe717439c685856a4931bfa1f3e1e3f7` (Mesa 26.3.1).

The Switch port builds a static `libvulkan.a`; the application links it directly. There is no system Vulkan loader or ICD installation step. Its Horizon backend owns GPU memory, VM, command submission, syncpoint fences, and cache maintenance.

Documented Horizon limitations include no POSIX file descriptors or DMA-BUF, and no `VK_KHR_external_memory_fd`, `VK_EXT_external_memory_dma_buf`, or `VK_EXT_map_memory_placed`. ParaLLEl-RDP's external-host-memory import is optional: the pinned renderer explicitly falls back to a slower staging/device-buffer path when `VK_EXT_external_memory_host` is unavailable.

## Requirements extracted from the pinned ParaLLEl-RDP revision

ParaLLEl-RDP pin: `1cecd042b2619bc505c12bfdc713808386f2b54d`.

Direct hard requirements from `Renderer::init_caps()` and the pinned VI/RDP source:

- Vulkan 1.2.
- Vulkan 1.1 `storageBuffer16BitAccess`.
- Vulkan 1.2 `storageBuffer8BitAccess`.
- A queue family supporting both graphics and compute.
- `VK_FORMAT_R8_UINT`, `VK_FORMAT_R16G16B16A16_UINT`, and `VK_FORMAT_R32G32B32A32_SINT` uniform texel-buffer support.
- `VK_FORMAT_R8G8B8A8_UINT` storage-image, sampled-image, and color-attachment support.
- `VK_FORMAT_R8G8B8A8_UNORM` color-attachment, sampled-image, transfer-source, and transfer-destination support.

Optional acceleration/fallback paths:

- `shaderInt8` and `shaderInt16` enable smaller integer arithmetic; the renderer falls back to 32-bit arithmetic.
- Compute subgroup operations (basic, ballot, vote, arithmetic) and subgroup size 32–64 enable optimized tile/depth paths; the renderer has non-subgroup paths.
- `VK_EXT_external_memory_host` is optional; without it, ParaLLEl-RDP copies RDRAM through staging/device buffers.
- Timeline semaphore capability is reported for planning, but it is not treated as a hard preflight requirement by the current pinned `init_caps()` check.

## In-project probe

`source/vulkan_probe.c` creates a Vulkan 1.2 instance, selects a physical device with a graphics+compute queue, queries Vulkan 1.1/1.2 feature structures, subgroup properties, the required texel-buffer and VI/RDP image formats, and the optional external-host-memory extension. The Switch frontend displays the device name, API version, hard-requirement result, and optional feature status.

The probe is independent of ParaLLEl-RDP initialization. The source now also contains the Granite/ParaLLEl-RDP backend path, which will fail cleanly if the runtime cannot create a suitable device or the renderer rejects its capabilities.

## Build path

The manual GitHub Actions workflow checks out Mesa Switch at the exact pin, runs its Docker-based `build-switch.sh` cross-build, packages the resulting `libvulkan.a` and matching Khronos headers, installs them into devkitPro portlibs, and links the NRO against that SDK.

The workflow has not been run and the probe has not been executed on a Switch. Therefore the provider and probe are integrated into the build path, but actual hardware capability results remain unverified.

## Remaining after this checkpoint

- Run the manual workflow and read the physical-device probe output on Switch.
- Resolve any missing hard requirements while retaining NVK and ParaLLEl-RDP.
- Run the NRO build and validate the static Volk/NVK entry-point bridge.
- Execute the physical-device probe and confirm the ParaLLEl-RDP `device_is_supported()` result on hardware.
- Validate command submission, SyncFull timeline completion, VI register forwarding, and scanout on Switch.
