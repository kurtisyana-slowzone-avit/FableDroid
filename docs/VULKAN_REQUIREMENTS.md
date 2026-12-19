# Vulkan Requirements and Fallback Paths (T-024)

This document catalogs every Vulkan API version, device extension, feature flag, hardware limit, and image format checked by the FableDroid Vulkan renderer (`thirdparty/rexglue-sdk` with `thirdparty/rexglue-sdk-android.patch` applied).

## Key findings

1. **Android 16 KB host page blocker (from [docs/investigations/16kb-pages.md](investigations/16kb-pages.md), Finding 1):** Until `T-065` aligns the compiled `0xE0000000` physical heap offset dynamically on Android, `requirements::CheckRequirements` enforces `sysconf(_SC_PAGESIZE) <= 4096` on Android GPU-emulation startup and records a clear failure in `gpu_report.json` instead of corrupting guest memory silently.
2. **Android default `vulkan_require_geometry_shader` and `vulkan_require_fill_mode_non_solid`:** Both cvars currently default to `!REX_PLATFORM_MAC` (`true` on Android) in `src/ui/vulkan/vulkan_device.cpp`, even though the renderer already implements fallback paths when `geometryShader` or `fillModeNonSolid` is absent (`VulkanPrimitiveProcessor::Initialize`, `VulkanPipelineCache::GetPipelineDescription`). On devices that omit either feature, players or future downlevel tests can override them to `false` in `fable_2.overrides.toml`.
3. **Hard vs. optional separation:** A conformant **Vulkan 1.1** device with **zero optional extensions** (only `VK_KHR_swapchain`, `independentBlend`, `fragmentStoresAndAtomics`, `vertexPipelineStoresAndAtomics`, and a graphics+compute+present queue) satisfies every mandatory rule in `src/ui/vulkan/requirements.cpp`.

## 1. Platform & API version floor

| Item | Classification | Checked in | Fallback / behaviour when absent |
|---|---|---|---|
| Vulkan API `1.1.0` (Android) | **Required** (Android floor; desktop allows 1.0) | `src/ui/vulkan/requirements.cpp` (`CheckRequirements`) via `VulkanDevice::CreateIfSupported` | Stops device creation, writes `failure` + `failure.missing_requirements` to `gpu_report.json` |
| Host kernel page size `<= 4096` bytes (Android) | **Required** (temporary until `T-065`) | `src/ui/vulkan/requirements.cpp` (`CheckRequirements`) | Stops startup with clear message in `gpu_report.json` instead of 4 KB heap offset corruption |
| Graphics + Compute queue family | **Required** | `src/ui/vulkan/requirements.cpp` (`CheckRequirements`) | Device rejected cleanly |
| Present-capable queue family | **Required** (when `with_swapchain`) | `src/ui/vulkan/requirements.cpp` (`CheckRequirements`) | Device rejected cleanly |

## 2. Device extensions

| Extension | Promoted | Classification | Checked in | Fallback when absent |
|---|---|---|---|---|
| `VK_KHR_swapchain` | — | **Required** (when `with_swapchain`) | `requirements.cpp` / `vulkan_presenter.cpp` | Stops startup cleanly |
| `VK_KHR_dedicated_allocation` | 1.1 | Optional | `vulkan_mem_alloc.cpp`, `command_processor.cpp`, `shared_memory.cpp`, `texture_cache.cpp` | Standard VMA / sub-allocated device memory |
| `VK_KHR_get_memory_requirements2` | 1.1 | Optional | `vulkan_mem_alloc.cpp` | Vulkan 1.0 `vkGetBufferMemoryRequirements` / `vkGetImageMemoryRequirements` |
| `VK_KHR_bind_memory2` | 1.1 | Optional | `vulkan_mem_alloc.cpp` | Vulkan 1.0 `vkBindBufferMemory` / `vkBindImageMemory` |
| `VK_KHR_sampler_ycbcr_conversion` | 1.1 | Optional | `vulkan_device.cpp` | Standard RGB sampling / shader conversion |
| `VK_KHR_maintenance1` | 1.1 | Optional | `vulkan_device.cpp` | Required only when using YCbCr conversion |
| `VK_KHR_driver_properties` | 1.2 | Optional | `vulkan_device.cpp` (`CreateIfSupported`) | Driver name/info/ID recorded as `null` in `gpu_report.json`; quirk matching falls back to `vendorID`/`deviceID`/`driverVersion` |
| `VK_KHR_sampler_mirror_clamp_to_edge` | 1.2 | Optional | `texture_cache.cpp` (`GetAddressMode`) | Falls back to `VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT` or `CLAMP_TO_EDGE` |
| `VK_KHR_image_format_list` | 1.2 | Optional | `texture_cache.cpp` (line 1185) | Creates mutable views without `VkImageFormatListCreateInfo` |
| `VK_KHR_shader_float_controls` | 1.2 | Optional | `pipeline_cache.cpp` (`VulkanPipelineCache::Initialize`) | Emits shaders without float-control execution modes |
| `VK_KHR_spirv_1_4` | 1.2 | Optional | `pipeline_cache.cpp` | Emits SPIR-V 1.0 / 1.3 bytecode |
| `VK_KHR_dynamic_rendering` | 1.3 | Optional | `command_processor.cpp`, `pipeline_cache.cpp`, `render_target_cache.cpp` | Classic `VkRenderPass` / `VkFramebuffer` path (`vulkan_dynamic_rendering` fallback) |
| `VK_KHR_maintenance4` | 1.3 | Optional | `vulkan_mem_alloc.cpp` | Standard VMA allocation path |
| `VK_EXT_shader_demote_to_helper_invocation` | 1.3 | Optional | `pipeline_cache.cpp` / SPIR-V translator | Uses `OpKill` instead of `OpDemoteToHelperInvocation` |
| `VK_EXT_shader_stencil_export` | — | Optional | `render_target_cache.cpp` (lines 2448, 4474, 4944) | Multi-pass stencil transfer fallback (bit-by-bit stencil clears/writes) |
| `VK_EXT_fragment_shader_interlock` | — | Optional | `render_target_cache.cpp` (line 220) | Framebuffer-object (`fbo`) render-target path instead of FSI (`rasterizer_ordered_views`) |
| `VK_EXT_memory_budget` | — | Optional | `vulkan_mem_alloc.cpp` (line 69) | VMA tracks budgets from heap sizes alone |
| `VK_EXT_non_seamless_cube_map` | — | Optional | `texture_cache.cpp` (line 839) | Standard seamless cube map filtering |
| `VK_EXT_custom_border_color` | — | Optional | `texture_cache.cpp` (lines 883–921) | Standard Vulkan black/white border colors |
| `VK_EXT_robustness2` (`nullDescriptor`) | — | Optional | `texture_cache.cpp` (lines 661, 2962) | Binds a real 1×1 dummy texture/image view for unbound slots |
| `VK_KHR_portability_subset` | — | Optional (MoltenVK) | `vulkan_device.cpp` (lines 799–817) | Non-portability devices imply full core semantics |

## 3. Core & extended device features

| Feature | Classification | Checked in | Fallback when absent |
|---|---|---|---|
| `independentBlend` | **Required** (GPU emulation) | `requirements.cpp`, asserted in `pipeline_cache.cpp` / `render_target_cache.cpp` | None (per-attachment blend/write-mask required for Xenos MRTs) |
| `fragmentStoresAndAtomics` | **Required** (GPU emulation) | `requirements.cpp` | None (required for EDRAM/memexport/shared-memory writes) |
| `vertexPipelineStoresAndAtomics` | **Required** (GPU emulation) | `requirements.cpp` | None (required for memexport from vertex shaders) |
| `geometryShader` | **Conditional** (`vulkan_require_geometry_shader`) | `requirements.cpp`, `primitive_processor.cpp` (line 54), `pipeline_cache.cpp` (line 1897) | Disables GS primitive emulation (point sprites / rect lists fall back to index/compute paths) |
| `fillModeNonSolid` | **Conditional** (`vulkan_require_fill_mode_non_solid`) | `requirements.cpp`, `pipeline_cache.cpp` (lines 1800, 1833, 1916) | Falls back to `VK_POLYGON_MODE_FILL` for wireframe/point draws |
| `robustBufferAccess` | Optional | `vulkan_device.cpp` (line 761, gated by `vulkan_robust_buffer_access`) | Out-of-bounds buffer reads rely on shader bounds guards |
| `fullDrawIndexUint32` | Optional | `command_processor.cpp` (line 4468), `primitive_processor.cpp` (line 66) | Splits/clamps 32-bit index draws |
| `tessellationShader` | Optional | `command_processor.cpp` (lines 956, 1003), `shared_memory.cpp` (line 388) | Skips tessellation stages |
| `sampleRateShading` | Optional | `render_target_cache.cpp` (lines 222, 2647, 2729, 4359, 4445) | Masks samples / disables per-sample FSI & transfer shading |
| `depthClamp` | Optional | `pipeline_cache.cpp` (lines 1776, 1908) | Omits `depthClampEnable` (normal clipping) |
| `samplerAnisotropy` | Optional | `texture_cache.cpp` (line 3163) | Clamps anisotropy to `1.0` |
| `occlusionQueryPrecise` | Optional | `vulkan_device.cpp` | Imprecise boolean occlusion queries |
| `shaderClipDistance` / `shaderCullDistance` | Optional | `pipeline_cache.cpp` (lines 1222–1248) | Emulates user clip planes in fragment shader discard when unavailable |
| `sparseBinding` / `sparseResidencyBuffer` | Optional | `shared_memory.cpp` (line 99), `texture_cache.cpp` (line 2097) | Contiguous linear buffer allocation for 512 MB shared memory / scaled resolves |
| `dynamicRendering` | Optional | `command_processor.cpp`, `pipeline_cache.cpp`, `render_target_cache.cpp` | Traditional `VkRenderPass` / `VkFramebuffer` |
| `uniformBufferStandardLayout` / `scalarBlockLayout` | Optional (Vulkan 1.2) | `vulkan_device.cpp` | Standard std140/std430 layout |
| `shaderDemoteToHelperInvocation` | Optional (Vulkan 1.3) | `vulkan_device.cpp` / SPIR-V translator | `OpKill` discard |

## 4. Hardware limits

All limits are read dynamically from `VkPhysicalDeviceLimits` in `VulkanDevice::CreateIfSupported` and adapted at runtime:

- **Dimensions:** `maxImageDimension2D`, `maxImageDimension3D`, `maxImageDimensionCube`, `maxImageArrayLayers`, `maxFramebufferWidth`, `maxFramebufferHeight`, `maxViewportDimensions[0..1]` clamp resolution scaling and render-target/texture dimensions (`render_target_cache.cpp`, `texture_cache.cpp`, `command_processor.cpp`).
- **Buffers & alignment:** `maxStorageBufferRange`, `maxTexelBufferElements` (`shared_memory.cpp` line 78 disables texel-buffer reads if `< 512 MB / 4`), `minUniformBufferOffsetAlignment`, `minStorageBufferOffsetAlignment`, `nonCoherentAtomSize`, `optimalBufferCopyOffsetAlignment`, `optimalBufferCopyRowPitchAlignment`.
- **Descriptors & samplers:** `maxSamplerAllocationCount` (caps sampler cache in `texture_cache.cpp:3161`), `maxPerStageDescriptorStorageBuffers` (disables FSI if too small in `render_target_cache.cpp:224`), `maxSamplerAnisotropy`.
- **Sample counts:** `framebufferColorSampleCounts`, `framebufferDepthSampleCounts`, `framebufferStencilSampleCounts`, `sampledImageIntegerSampleCounts` dynamically gate 2x/4x MSAA and integer-transfer sample counts (`render_target_cache.cpp:383–411`).

## 5. Image formats (`VkFormat`)

Formats are probed dynamically with `vkGetPhysicalDeviceFormatProperties` during initialization:

- **Render targets (`render_target_cache.cpp`):**
  - Core required by Vulkan spec: `VK_FORMAT_R8G8B8A8_UNORM`, `VK_FORMAT_A8B8G8R8_UNORM_PACK32`, `VK_FORMAT_R8G8B8A8_SRGB`, `VK_FORMAT_R16G16_SFLOAT`, `VK_FORMAT_R16G16B16A16_SFLOAT`, `VK_FORMAT_R32_SFLOAT`, `VK_FORMAT_R32G32_SFLOAT`, `VK_FORMAT_D32_SFLOAT_S8_UINT`.
  - Optional with implemented fallbacks: `VK_FORMAT_D24_UNORM_S8_UINT` → falls back to `VK_FORMAT_D32_SFLOAT_S8_UINT`; `VK_FORMAT_R16G16_SNORM` / `VK_FORMAT_R16G16B16A16_SNORM` → `R16G16_SFLOAT` / `R16G16B16A16_SFLOAT`; `VK_FORMAT_R16G16B16A16_UNORM` (gamma RT) → `VK_FORMAT_R8G8B8A8_UNORM`; `VK_FORMAT_B10G11R11_UFLOAT_PACK32` → `VK_FORMAT_R16G16B16A16_SFLOAT`; integer copy formats (`R16G16_UINT`, `R16G16B16A16_UINT`, `R32_UINT`, `R32G32_UINT`) checked per-format before enabling integer RT transfers.
- **Textures (`texture_cache.cpp`):**
  - Core Vulkan formats (`R8`, `R8G8`, `R8G8B8A8`, `B4G4R4A4`, `R16/R32` float) are always available; optional BCn (`BC1`/`BC2`/`BC3`), `R16*_UNORM/SNORM`, and YCbCr (`G8B8G8R8_422` / `B8G8R8G8_422`) formats are probed via `vkGetPhysicalDeviceFormatProperties` and fall back to compute-decompressed RGBA8/RGBA16F formats when unsupported.
- **Swapchain (`vulkan_presenter.cpp`):** Prefers `VK_FORMAT_R8G8B8A8_UNORM` (`SRGB_NONLINEAR`) on Android, falling back to `VK_FORMAT_B8G8R8A8_UNORM`, any sRGB format, or `surface_formats.front()`.
