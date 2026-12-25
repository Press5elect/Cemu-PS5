# 04 — Cemu's Vulkan renderer on the PS5 RADV stack: feasibility

Date: 2026-12-20. Cemu upstream at `2a7f632d` (2026-12-17). Read-only study; nothing was built or run.

Labels used on every statement:

- **VERIFIED**: read in source or in the owner's documents, with a `path:line` citation (Cemu paths are relative to `/home/user/cemu-research/Cemu/src/`, and `Vk/` is short for `Cafe/HW/Latte/Renderer/Vulkan/`).
- **INFERRED**: follows from verified facts or from upstream Mesa/RADV behaviour, but has not been checked on this stack.
- **UNKNOWN**: needs a console test.

---

## 0. Verdict

**Yes. Cemu's Vulkan renderer can be reused almost unchanged.** It already runs on desktop RADV, and the PS5 driver is RADV on Mesa 27.0-devel with a console winsys. The work is platform plumbing in about six files, with no renderer redesign:

1. Function loading: point the macro table at `vk_icdGetInstanceProcAddr`.
2. Surface: add a `VK_KHR_display` plane surface.
3. Instance extensions: `VK_KHR_display` in place of the window-system extension.
4. A PS5 `WindowSystem` implementation without wxWidgets.
5. Removing the Linux-only per-title `fork()`/`execl` workaround and the Windows-only vsync driver from the PS5 build.
6. Thread-count and cache-write policy.

Everything Cemu requires (`VK_KHR_swapchain`, `VK_KHR_sampler_mirror_clamp_to_edge`, Vulkan 1.1, the core features it forces on) is expected from RADV on GFX10.3. Every other extension or feature it uses has a coded fallback. That makes the risk runtime-only:

- the PS5 driver's known cold-shader-cache hang history;
- shader and pipeline compile stalls with a cold cache;
- the renderer's deliberate CPU↔GPU sync points;
- the single display, which means the GamePad (DRC) image must share the TV swapchain.

None of this is a blocker to the first picture. None of it is proven either: no Cemu code has run on the console.

Out of reach without game-specific work: FSR 2/3/4 (VERIFIED, §A5). No depth, motion vectors or jitter exist at output time.

---

## A. Cemu side

### A1. Instance/device creation and function loading

**Loading (VERIFIED).**

- Vulkan entry points come from a macro table, `Vk/VulkanAPI.h:18-46`:
  - `VKFUNC` covers the global commands and is resolved with `dlsym`/`GetProcAddress`.
  - `VKFUNC_INSTANCE` is resolved with `vkGetInstanceProcAddr(instance, …)`.
  - `VKFUNC_DEVICE` is resolved with `vkGetDeviceProcAddr(device, …)`.
- `CMakeLists.txt:201-204` defines `VK_NO_PROTOTYPES` and uses the bundled `dependencies/Vulkan-Headers`. Submodule pin `01393c3`, not checked out here.
- On Linux/BSD, `Vk/VulkanAPI.cpp:146-157` calls `dlopen("libvulkan.so[.1]")`, and `InitializeGlobalVulkan`, `InitializeInstanceVulkan` and `InitializeDeviceVulkan` (`:159-212`) each call `dlopen` again.
- ImGui's Vulkan backend uses the same table: `imgui/imgui_impl_vulkan.h:26` includes `VulkanAPI.h`. One redirect therefore covers ImGui too.

**What has to change (INFERRED, following the owner's proven pattern).**

- Add a `__PROSPERO__` branch in `VulkanAPI.cpp` / `VulkanAPI.h`:
  - Resolve only the true global commands through `vk_icdGetInstanceProcAddr(NULL, …)`: `vkCreateInstance`, `vkEnumerateInstanceExtensionProperties`, `vkEnumerateInstanceVersion`, and `vkGetInstanceProcAddr` itself.
  - Resolve `vkGetDeviceProcAddr` and `vkEnumerateDeviceExtensionProperties` after the instance exists. Cemu puts them in the global group (`Vk/VulkanAPI.h:54,56`), and a NULL-instance lookup of them is not expected to return a pointer. Upstream Mesa's `vk_instance_get_proc_addr` returns only global commands for a NULL instance.
- Crux2's PCSX2 port does exactly this in its `VKLoader.cpp`: `/home/user/Crux2/ps5/patches/pcsx2/ps5.patch:20833-20881` (VERIFIED). It also supplies:
  - a no-layers stub for `vkEnumerateInstanceLayerProperties`;
  - a `vkDestroyInstance` that is looked up at the call, because "the driver's lookup gives out vkDestroyInstance only for an instance" (`ps5.patch:20845-20852`, VERIFIED).
- The skill's canonical recipe is in `ps5-homebrew/references/vulkan-on-radv.md:27-52` (VERIFIED).

**Instance (VERIFIED, `Vk/VulkanRenderer.cpp:517-576`, `:1507-1579`).**

- `apiVersion` comes from `vkEnumerateInstanceVersion`. The PS5 reports 1.4 (`vulkan-on-radv.md:6`, VERIFIED).
- Required instance extensions: `VK_KHR_surface` plus one platform surface extension (Win32, Xlib or Wayland, or Metal), and `VK_EXT_debug_report` only when the validation log is on.
- Optional: `VK_EXT_debug_utils`.
- A missing required extension throws (`:1566-1574`).
- The PS5 needs `VK_KHR_display` added under a new branch. Without one, the `#elif BOOST_OS_LINUX || BOOST_OS_BSD` branch would ask for Xlib. INFERRED: the PS5 compiler defines `__FreeBSD__`, because Crux2 had to exclude it explicitly (`ps5.patch:905`, `#if defined(__FreeBSD__) && !defined(__PROSPERO__)`, VERIFIED). So Boost.Predef will probably set `BOOST_OS_BSD` and pull in every `BOOST_OS_LINUX || BOOST_OS_BSD` branch: `dlopen`, Xlib/XCB entries in the table (`Vk/VulkanAPI.h:133-139`), and the surface code. Each of those needs a `__PROSPERO__` guard placed before the BSD test.

**Physical device selection (VERIFIED, `:592-650`, `:1581-1602`, `:1404-1432`).**

- The constructor creates a temporary surface from `WindowSystem::GetWindowInfo().window_main` (`:593`) and uses it in `IsDeviceSuitable`. That check needs a graphics queue and a present queue, Vulkan ≥ 1.1, the required extensions, and non-empty surface formats and present modes.
- The temporary surface is destroyed after device creation (`:803`). A second surface is then created for the swapchain (`SwapchainInfoVk.cpp:10-19`).
- Creating, destroying and recreating a display-plane surface on the VideoOut WSI is **UNKNOWN**. If it misbehaves, keep one surface. Small change.

**Device extensions (VERIFIED).**

- Required: `VK_KHR_swapchain` and `VK_KHR_sampler_mirror_clamp_to_edge` (`:64-68`). If either is missing, the device is unsuitable.
- Optional list (`:46-62`; detection `:1463-1480`; enable `:1338-1379`):

| Optional extension | Use in Cemu | If missing (VERIFIED) |
| --- | --- | --- |
| `VK_EXT_depth_range_unrestricted` | Latte depth ranges outside 0..1 | silently not used (`:1343`) |
| `VK_NV_fill_rectangle` | RECTS primitive | RECTS emulated by a generated geometry shader (`Vk/VulkanPipelineCompiler.cpp:14-…`, `:537`); without GS either, a CPU fallback or the draw is skipped (`Vk/VulkanRendererCore.cpp:1506-1514`) |
| `VK_EXT_pipeline_creation_feedback` | stats | none |
| `VK_EXT_filter_cubic` | the source comment says "not supported by any device yet" | none |
| `VK_EXT_external_memory_host` | the buffer-cache host import, **commented out** (`:3901-3918`) | none in practice |
| `VK_KHR_synchronization2` | extension enabled; feature never enabled; `vkCmdPipelineBarrier2KHR` never called (grep) | none |
| `VK_KHR_shader_float_controls` (`shaderRoundingModeRTEFloat32`) | rounding mode | logs "rendering issues might occur" (`:340-342`) |
| `VK_KHR_present_wait` + `VK_KHR_present_id` | limits queued presents to `m_maxQueued` (`:3107-3120`) | no limit beyond the per-frame fence (below) |
| `VK_EXT_depth_clip_enable` | Latte clip control | logged only (`:362-364`) |
| `VK_EXT_pipeline_robustness` | per-pipeline robustness | falls back to the global `robustBufferAccess=TRUE` (`:697-705`) |
| `VK_KHR_vertex_attribute_divisor` (needs non-zero first instance and `maxVertexAttribDivisor` ≥ 0xFFFF) | instancing | shader-side fallback (`:371-374`) |
| `VK_EXT_attachment_feedback_loop_layout` + `_dynamic_state` | sampling a bound render target | off when either is absent (`:375-380`, `VulkanRenderer.h:965`) |
| `VK_EXT_custom_border_color` (needs `customBorderColorWithoutFormat`) | arbitrary border colours | "Cannot emulate arbitrary border color" (`:351-360`) |
| `VK_EXT_pipeline_creation_cache_control` (feature) | **asynchronous pipeline compilation** (`FAIL_ON_PIPELINE_COMPILE_REQUIRED`, `Vk/VulkanPipelineCompiler.cpp:972`, `:1024`) | async compile off, with an on-screen warning (`:344-350`) |
| `VK_KHR_dynamic_rendering` | hard-disabled (`:1473`) | n/a |
| `VK_EXT_tooling_info`, `VK_KHR_driver_properties` | diagnostics; vendor detection | n/a |

- Not used at all (VERIFIED by grep):
  - `VK_EXT_transform_feedback`: streamout is done with storage-buffer writes in the vertex shader, which needs `vertexPipelineStoresAndAtomics` (`:707-709`).
  - `VK_EXT_robustness2`, nested command buffers, mesh shaders, descriptor buffers, `VK_EXT_extended_dynamic_state*`.

**Core features forced or requested (VERIFIED, `:677-709`).**

| Feature | How Cemu sets it |
| --- | --- |
| `independentBlend`, `samplerAnisotropy`, `imageCubeArray`, `occlusionQueryPrecise`, `depthClamp`, `depthBiasClamp` | forced TRUE, with no check (device creation fails if absent) |
| `logicOp` | taken if offered, else logged |
| `geometryShader` | taken if offered, else logged |
| `vertexPipelineStoresAndAtomics` | taken if offered, else "streamout … will not render correctly" |
| `robustBufferAccess` | TRUE only without pipeline_robustness |

**Vendor handling (VERIFIED, `:192-246`).**

- `driverID == VK_DRIVER_ID_MESA_RADV` sets `m_vendor = GfxVendor::Mesa`, overriding AMD (`:219-220`).
- Consequences on the PS5 (INFERRED: the PS5 RADV reports the RADV driver ID):
  - `VulkanRendererCore.cpp:957-968` uses a 64 KiB uniform-buffer descriptor range instead of `VK_WHOLE_SIZE` (the AMD branch is not taken). This is identical to desktop Linux RADV.
  - Graphic packs with `vendorFilter = mesa` apply (`Cafe/GraphicPack/GraphicPack2.cpp:324-339`, `:976-981`).
  - `LatteGPUState.glVendor` stays UNKNOWN (`Core/LatteThread.cpp:139-153`); it only matters for OpenGL.
- The multithreaded-compile restriction applies to Nvidia only (`:226-244`).

### A2. Surface, swapchains, present

**Surface creation (VERIFIED).**

- `VulkanRenderer::CreateFramebufferSurface` (`:1683-1698`) switches on the platform: Win32, Xlib, Wayland (Xcb exists but is unused), Cocoa. There is no Android or display path.
- `WindowSystem::WindowHandleInfo` (`gui/interface/WindowSystem.h:7-18`) carries a `Backend` enum plus `display` and `surface` pointers.
- `WindowSystem` is an **interface namespace** implemented by `gui/wxgui/wxWindowSystem.cpp`. A PS5 frontend can implement it without wx: `GetWindowInfo`, `GetWindowPhysSize`, `GetPadWindowPhysSize`, `IsPadWindowOpen`, `IsKeyDown`, and the rest at `WindowSystem.h:94-125`.

**Plugging in `VK_KHR_display` (INFERRED; the pattern is VERIFIED in Crux2 `ps5.patch:21074-21258` and the skill `vulkan-on-radv.md:58-74`).**

- Add a `Backend::Display` value and a `CreateDisplaySurface(instance, physicalDevice)`:
  1. first display;
  2. mode chosen by size and rate;
  3. a plane whose `currentDisplay` is NULL or this display;
  4. `vkCreateDisplayPlaneSurfaceKHR` with identity transform and opaque alpha.
- Add four `VKFUNC_INSTANCE` entries: `vkGetPhysicalDeviceDisplayPropertiesKHR`, `vkGetPhysicalDeviceDisplayPlanePropertiesKHR`, `vkGetDisplayModePropertiesKHR`, `vkCreateDisplayPlaneSurfaceKHR`.
- `CreateFramebufferSurface` needs the physical device for this, so give it a PS5 overload or a stored member.

**Swapchain (VERIFIED, `Vk/SwapchainInfoVk.cpp`).**

- Image count `max(2, minImageCount)` (`:35-40`). The PS5 offers 3 to 5 images (`vulkan-on-radv.md:19`, VERIFIED). Crux2 deliberately uses 5 (`ps5.patch` VKSwapChain hunk, `std::clamp<u32>(5, …)`, VERIFIED).
- Usage `COLOR_ATTACHMENT | TRANSFER_DST` (`:44`). `TRANSFER_DST` is needed because `ClearColorImageRaw` clears swapchain images. Support for it on the VideoOut WSI is INFERRED, since Mesa's common WSI normally includes it, and UNKNOWN on the console.
- Format: `B8G8R8A8_UNORM`/sRGB-nonlinear preferred (`:315-327`), which matches the skill's recommendation.
- Extent: `currentExtent` when defined (`:329-338`).
- **Recreate-loop hazard (VERIFIED):** `VulkanRenderer::UpdateSwapchainProperties` (`Vk/VulkanRenderer.cpp:3031-3065`) recreates the swapchain whenever `WindowSystem::GetWindowPhysSize` differs from the swapchain extent. The PS5 `WindowSystem` must therefore return the display mode's `visibleRegion`.

**Present modes (VERIFIED, `:340-371`).**

- The config `vsync` default is 0, meaning Immediate (`config/CemuConfig.h:445`). Mailbox and Immediate fall back to FIFO with a log line.
- FIFO sets `m_maxQueued = 1`.
- Mode 3, "SYNC_AND_LIMIT", calls `LatteTiming_EnableHostDrivenVSync` → `VsyncDriver_startThread`, which is `cemu_assert_unimplemented()` outside Windows (`Vk/VsyncDriver.cpp:203-207`). **That mode must be hidden on the PS5.** The skill forbids a title from opening VideoOut itself besides the WSI (`vulkan-on-radv.md:72-74`, VERIFIED).
- The PS5 offers FIFO only (`/home/user/PSGopher/docs/dev/graphics.md:53`, citing PS5_Vulkan, VERIFIED as the owner's record).

**Two swapchains (VERIFIED).**

- `m_mainSwapchainInfo` and `m_padSwapchainInfo` (`Vk/VulkanRenderer.cpp:1012-1025`). The pad swapchain uses `canvas_pad` (`SwapchainInfoVk.cpp:12`).
- The PS5 has one display and one plane (Crux2 comment `ps5.patch:21074-21076`, VERIFIED).
- So `IsPadWindowOpen()` returns false and no pad swapchain is created. Cemu then already shows the DRC image on the TV swapchain when the GamePad view is toggled (§C3).

**Window-handle coupling (VERIFIED).**

- The renderer is constructed and its surface initialised by the wx canvas: `gui/wxgui/canvas/VulkanCanvas.cpp:20-38`.
- On the PS5, the frontend makes `g_renderer = std::make_unique<VulkanRenderer>()` and calls `InitializeSurface(size, true)` before `Latte_Start()`.

### A3. Shader path and caches

**Pipeline (VERIFIED).**

1. The Latte decompiler emits GLSL `#version 430` with ARB extensions (`LegacyShaderDecompiler/LatteDecompilerEmitGLSL.cpp:3869-3874`).
2. `RendererShaderVk::CompileInternal` runs glslang in-process, targeting Vulkan 1.1 and SPIR-V 1.3 (`Vk/RendererShaderVk.cpp:267-384`; `:306-308` sets the environment).
3. `vkCreateShaderModule` follows.
4. There is no runtime SPIR-V reflection or SPIRV-Cross. glslang is linked as a library (`vcpkg.json` "glslang"; root `CMakeLists.txt:158`).

**Threads (VERIFIED).**

| Pool | Count | Where |
| --- | --- | --- |
| GLSL→SPIR-V | fixed 2 threads (`threadCount = 2`) | `Vk/RendererShaderVk.cpp:131-139` |
| Pipeline compile | `2 + (cores − 3)`, capped at 8 | `Vk/VulkanPipelineCompiler.cpp:1120-1138` |
| Loading-time pipeline cache compile | `clamp(cores, 1, 8)` | `Vk/VulkanPipelineStableCache.cpp:49-58` |

- "Cores" is `std::thread::hardware_concurrency()` on non-Windows (`util/helpers/helpers.cpp:235-273`).
- On the console, `sysconf` reports 16 CPUs while a title runs on 13 (0-12) (`/home/user/PSGopher/docs/history/porting-analysis.md:58`, citing PS5_PayloadSDK `PROBE.md`, VERIFIED as the owner's record). `hardware_concurrency` most likely reports 16 too (INFERRED), giving 8 pipeline threads plus 2 shader threads beside Cemu's CPU and GPU threads. Cap these explicitly on the PS5.

**Caches on disk (VERIFIED).**

| Cache | Path | Content |
| --- | --- | --- |
| Transferable shaders | `shaderCache/transferable/<tid>_shaders.bin` | (`Core/LatteShaderCache.cpp:403`) |
| Transferable pipelines | `shaderCache/transferable/<tid>_vkpipeline.bin` | pipeline keys, `Vk/VulkanPipelineStableCache.cpp:36` |
| Precompiled SPIR-V | `shaderCache/precompiled/<tid>_spirv.bin` | `Vk/RendererShaderVk.cpp:439-447`; read only while the loading screen preloads (`s_isLoadingShadersVk`), written whenever a game shader compiles (`:377-382`) |
| Driver pipeline cache | `shaderCache/driver/vk/<tid>.bin` | whole `vkGetPipelineCacheData` blob, **rewritten in full** by `vkDriverPlCache` about 15 s after any change (`Vk/VulkanRenderer.cpp:2359-2433`, `:2436-2475`) |

- The `FileCache` format appends one entry at a time with file-table updates (`Cemu/FileCache/FileCache.cpp:121-122`, `:248-262`).

**Async compile and when it stalls (VERIFIED).**

- `GetConfig().async_compile` defaults to true (`config/CemuConfig.h:448`).
- In `draw_createGraphicsPipeline` (`Vk/VulkanRendererCore.cpp:233-283`), the heuristic `IsAsyncPipelineAllowed` (`:199-230`) decides whether a draw is non-essential. Essential draws compile synchronously:
  - quads of ≤ 6 indices without depth;
  - 1600×1600 targets (one shooter title);
  - special rules for Tekken Tag Tournament 2.
- An allowed draw first tries a non-blocking create, which fails at once when the pipeline is not cached (`FAIL_ON_PIPELINE_COMPILE_REQUIRED`). It then queues the pipeline, and the draw is **skipped** until it is ready.
- Shaders not yet compiled are compiled at once on the GPU thread via `PreponeCompilation` (`Vk/VulkanPipelineCompiler.cpp:930-946`). Surface-copy shaders always are (`Vk/VulkanSurfaceCopy.cpp:182-219`).

**Precompiled-shader handling per driver (VERIFIED).**

- The SPIR-V cache is driver-independent, because the cache id comes from `RendererShader::GeneratePrecompiledCacheId` (`Renderer/RendererShader.cpp:5`).
- Driver ISA caching is left to `VkPipelineCache` and to the driver's own disk cache.

### A4. Memory, resources, submission, sync

**Memory (VERIFIED).**

| Buffer | Size and placement |
| --- | --- |
| Texture memory | 128 MiB chunks (16 MiB first), device-local then host-local, halving on failure (`Vk/VKRMemoryManager.cpp:255-319`) — few large allocations |
| Staging ring | 32 MiB |
| Index ring | 4 MiB |
| Stride ring | 4 MiB (`Vk/VKRMemoryManager.h:253-255`) |
| Uniform ring | 16 MiB host-visible, coherent and cached preferred |
| Texture readback | 32 MiB |
| Occlusion queries | 1024 |
| Buffer cache | one 164 MiB device buffer (`Core/LatteThread.cpp:128`, `Vk/VulkanRenderer.cpp:3901-3919`) |

- Sources: `Vk/VulkanRenderer.h:148-152`, `Vk/VulkanRenderer.cpp:845-884`.
- Uploads go through the staging ring and `vkCmdCopyBufferToImage` (`texture_loadSlice`, `:3586-3687`).

**Texture formats (VERIFIED).**

- BC1–BC5 are used natively (`:2780-…`, requested list `:1982-1991`). There is no BC decode fallback, so the device must have BC. RADV has it (INFERRED).
- D24S8 falls back to D32S8 if unsupported (`:2512-2533`). Whether RADV on GFX10.3 offers D24S8 is UNKNOWN; either path works.
- R4G4, R5G6B5, R4G4B4A4 and A1R5G5B5 are probed and have decode fallbacks (`:2011-2049`).

**Command buffers (VERIFIED).**

- A pool of 128 primary command buffers with fences and semaphores (`VulkanRenderer.h:664-672`).
- `SubmitCommandBuffer` (`:2243-2328`) chains every submit on the previous one's semaphore with `ALL_COMMANDS`. It submits:
  - every 300 draws (`m_submitThreshold`, `:2325`);
  - on `RequestSubmitSoon`/`OnIdle`;
  - when a swapchain image is acquired, to wait on the acquire semaphore (`:2998`);
  - at `SwapBuffers` (`:3158-3170`).
- That is at least 2–3 submits per frame (INFERRED from the code paths).
- Per frame, `SwapBuffer` waits for the **previous frame's** command buffer (`:3089`) and for the acquire fence (`SwapchainInfoVk.cpp:204-209`).

**Where the CPU waits for the GPU (VERIFIED).**

1. Previous frame's fence at each present (`:3089`).
2. `vkWaitForPresentKHR`, up to 40 ms, when present_wait exists (`:3118`).
3. `GX2DrawDone`: on Vulkan it **always** inserts `IT_HLE_SYNC_ASYNC_OPERATIONS` (`Cafe/OS/libs/gx2/GX2_Event.cpp:218-235`). That forces all texture readbacks (`LatteTextureReadback_UpdateFinishedTransfers(true)` → `ForceFinish` → `WaitCommandBufferFinished`, `Vk/TextureReadbackVk.cpp:84-88`) and all occlusion queries (`LatteQuery_UpdateFinishedQueriesForceFinishAll` → `occlusionQuery_flush`, `Core/LatteQuery.cpp:108-112`, `Vk/VulkanQuery.cpp:189-192`) to finish. The command processor handles it at `Core/LatteCommandProcessor.cpp:1415-1419`, `:1720-1725`.
4. Blocking readback for CPU surface copies (`Core/LatteSurfaceCopy.cpp:94`).
5. Command-buffer pool exhaustion (`:2304-2309`).
6. Screenshots (`:1268-1269`).
7. `vkDeviceWaitIdle` on swapchain recreation (`:3005`), on ImGui texture deletion (`:2143`, `:2149`), and when ImGui's vertex buffer grows (`imgui/imgui_impl_vulkan.cpp:249`).

**Vendor-specific code (VERIFIED).** Only `VulkanRendererCore.cpp:957`, the AMD uniform range, which is not taken on RADV, and the Nvidia compile-thread check.

### A5. ImGui, output filters, screenshots, FSR readiness

**ImGui (VERIFIED).**

- `imgui_impl_vulkan` is Cemu's modified copy, using the Cemu function table (`imgui/imgui_impl_vulkan.h:26`).
- `ImguiInit` (`Vk/VulkanRenderer.cpp:1851-1898`) creates a LOAD/STORE render pass on the main swapchain format.
- Overlays, the shader-cache loading screen (`Core/LatteShaderCache.cpp:504-522`, `:562-662`), the software keyboard and error viewer render through it (`Core/LatteRenderTarget.cpp:994-998`).

**Output filters (VERIFIED).**

- Built in: copy, bicubic and Hermite, each with an upside-down variant (`Renderer/RendererOuputShader.h:20-74`).
- Selection is in `LatteRenderTarget_copyToBackbuffer` (`Core/LatteRenderTarget.cpp:893-999`). Graphic packs may supply output, upscale or downscale shaders, and those take precedence (`:919-945`; `GraphicPack2.h:162-167`).
- **No FSR1 is built in.** It could be added as an output shader (INFERRED). Crux2 has `fsr1.glsl` passes (`ps5.patch` "FSR 1.0. Two pipelines over resources/shaders/vulkan/fsr1.glsl", VERIFIED), and RTE ships FSR1 EASU/RCAS SPIR-V (`press5elect/rte/README.md`, VERIFIED).

**Data available at output time (VERIFIED).**

- The only input is the colour `LatteTextureView*` of the guest scan buffer (`LatteRenderTarget_copyToBackbuffer(LatteTextureView*, bool)`), plus its size.
- There is no depth, no motion vectors, no camera or projection, no jitter, and no previous-frame history.
- The guest renders with its own matrices in uniform registers that Cemu does not interpret.
- FSR 4 as integrated on the owner's stack needs colour, depth, motion vectors and jitter: `/home/user/PS5_RexGlue/thirdparty/ps5-fsr4/ps5_fsr4.h:13-19` (VERIFIED; that header also says it targets "ps5vk on PS5, or any conformant Vulkan 1.3 driver").
- So FSR 2/3/4 is not reachable generically. Only per-game hacks could feed it (INFERRED).

**Screenshots (VERIFIED).** `HandleScreenshotRequest` (`:1048-…`) copies to a buffer, submits and waits (`:1268-1269`), then encodes a PNG.

### A6. Threading

**Threads (VERIFIED).**

| Thread | What it does |
| --- | --- |
| wx main thread | constructs `VulkanRenderer` and creates the main swapchain (`gui/wxgui/canvas/VulkanCanvas.cpp:35-38`) |
| `LatteThread` (`Core/LatteThread.cpp:117-128`, started by `Latte_Start` `:220-229`) | calls `g_renderer->Initialize()`, then owns all recording, submission and present (`:112`) |
| Pad swapchain creation | happens wherever the canvas is created; the source admits this with "todo: figure out a way to exclusively create swapchain on main LatteThread" (`Vk/VulkanRenderer.cpp:1021-1022`) |
| `vkShaderComp` ×2, pipeline compilers ≤8, `plCacheCompiler` ≤8 (loading), `plCacheWriter`, `vkDriverPlCache` | helpers |

**PS5 plan (INFERRED).**

- Construct the renderer and its surface on the frontend thread before `Latte_Start`. Nothing in the renderer requires wx.
- All Vulkan recording stays on `LatteThread`, which avoids queue locking. The shader and pipeline threads only create objects, which Vulkan allows from any thread with the pipeline cache.

### A7. Known RADV/Mesa issues in the tree (VERIFIED)

1. **One open-world title's RADV/ACO GPU crash**, Mesa 25.3.0–26.0.4.
   - `LinuxBreathOfTheWildWorkaround` (`Vk/VulkanRenderer.cpp:418-515`, called at `:578-585`) checks the RADV version. On affected versions it `fork()`s and `execl("/proc/self/exe")` to probe for LLVM (`main.cpp:259-264`), then sets `RADV_DEBUG=llvm`.
   - Commits `b9b46ecb` and `391478b3`.
   - On the PS5 this must not be compiled: no `fork`/`exec`, and the console RADV is ACO-only ("RADV + ACO + NIR", `ps5-homebrew/references/stack.md`). The guard is `#if BOOST_OS_LINUX`, so it drops out unless Boost reports Linux.
   - The PS5 Mesa (27.0-devel) is outside the affected range anyway: the version check returns early for major > 26 (`:463`).
   - Whether that title triggers a *different* ACO problem on the PS5 is **UNKNOWN**.
2. **Four title-specific vertex shaders filtered** "to avoid AMD crash", on every backend and vendor (`Core/LatteShader.cpp:361-369`).
3. `RADV_DEBUG` is read through `getenv` (`:425`). On the PS5, environment variables must be `setenv` in `main` (`vulkan-on-radv.md:106-112`, VERIFIED).

---

## B. The PS5 RADV side (from the owner's repos)

### B1. Mesa base and patches per title (VERIFIED)

| Title | Mesa base | Patches |
| --- | --- | --- |
| Crux2 (default since v1.0.13) | PS5_Mesa pin `1ba9874` (PS5_Vulkan `f410e67`), plus `ps5/patches/mesa-27`: Mesa main `0618bfe0ffb` (2026-10-31, 27.0.0-devel) merged | 19 patches: 0001-0004, 0007, 0009-0017, 0020-0024 (`/home/user/Crux2/ps5/patches/mesa-27/README.md:1-30`) |
| Crux2 (held) | the refresh to `aead7293cfd` **hung the GPU at each game's first start with a cold shader cache** (`radv/ps5: the GPU has not reached submission …`), so it is held at `0618bfe0ffb` | `Crux2/ps5/patches/mesa-27/HOLD:1-5`; `Crux2/docs/dev/open-work.md:886-892` |
| OGBox 1.0.5 | the same series plus 0018 (a large buffer backed by several direct-memory ranges), 0019 (HDR10), 0025 (Mesa main `05eb1dc97c0`, 2026-11-20, plus 20 picked fixes up to `afec8ff3038`), 0026 | 22 patches (`/home/user/OGBox/ps5/patches/mesa-27/README.md`) |
| PSSwanStation | PS5_Mesa `75238ae4db32` (main of 2026-11-17) plus 20 patches including OGBox's 0025 | `/home/user/PSSwanStation/ps5/patches/README.md:13`, folder listing |
| PSFlycast | the same 20 patches as PSSwanStation | `/home/user/PSFlycast/shell/ps5/build-radv-psflycast.sh:12-18`, `shell/ps5/mesa/` |

OGBox's 0025 adapts ACO so it "no longer uses the null SGPR as a destination when `has_gfx101_hazards` is set … Crux2's refresh of 2026-11-15, which hung at a game's first start, had the change this fixes and not the fix" (`OGBox/ps5/patches/mesa-27/README.md`, 0025 bullet; VERIFIED as the owner's record). The newest proven base for a new title is therefore the OGBox/PSSwanStation series (INFERRED recommendation).

**What the patches do, broadly (VERIFIED from the READMEs).**

| Area | Patches |
| --- | --- |
| Diagnostics | breadcrumbs (0001); acquire-wait statistics (0022) |
| Threaded recording | queues push descriptors (0002, 0010) |
| VideoOut | 120 Hz settle (0003); VRR detection and variable refresh (0015-0017); queue depth `wsi_videoout_set_queue_depth` (0011); HDR10 (0019/0020) |
| Timed waits | condvar clock (0004); spin/sleep waits `RADV_PS5_WAIT_SPIN_US`/`_SLEEP_US` (0009) |
| Memory lifetime | destroyed buffers wait for the GPU, which was a console hang (0007); zombies reaped before allocating (0024) |
| Disk cache | index without `MAP_FIXED`, which would otherwise silently disable the disk cache (0013) |
| GPU workarounds | GFX10.1 hardware workarounds on the GFX10.3-identified PS5 GPU (0014) |
| Allocation speed and placement | non-temporal buffer zeroing (0021); top-down direct memory (0023) |

### B2. Features, extensions, limits known on the console

**Recorded as verified on the console (VERIFIED as the owner's record).**

| Fact | Source |
| --- | --- |
| Vulkan 1.4, device "PlayStation 5 GPU (RADV NAVI21)", conformanceVersion 0.0.0.0 | `vulkan-on-radv.md:5-21` |
| Fragment shading rate and fragment shader barycentrics absent | `vulkan-on-radv.md:24-25` |
| One graphics ring: graphics, compute and transfer families all submit to it; no async compute | `vulkan-on-radv.md:20`; `OGBox/docs/dev/handover.md:466-477` |
| `VK_EXT_external_memory_host` works | `PSGopher/docs/history/porting-analysis.md:54` |
| Host-visible memory cached and coherent | `PSGopher/docs/history/porting-analysis.md:55` |
| 12 GiB direct memory; 16 KiB pages | `porting-analysis.md:60,64` |
| `VK_KHR_calibrated_timestamps` reported | `PSGopher/docs/dev/graphics.md:76` |
| No `VK_EXT_rasterization_order_attachment_access` | `Crux2 ps5.patch:17605` |
| `VK_EXT_attachment_feedback_loop_layout`, `VK_EXT_image_compression_control`, `VK_EXT_external_memory_host`, `VK_KHR_shader_float16_int8` probed optionally by Crux2 | `ps5.patch:16576-16597`; whether each was present in the console log is not recorded in what I read: UNKNOWN |

**Geometry shaders (VERIFIED in the driver patch).** A geometry shader capturing transform feedback runs as compute on the PS5 driver (`no_legacy_gs`): `PSSwanStation/ps5/patches/PS5_Mesa/0008-Crux2-0012-mesa-27.0-devel.patch:93590-93600` and the `radv_gs_compute` code at `:83228`. Cemu uses no transform feedback (VERIFIED, A1), so its GS should take RADV's normal NGG GS path. INFERRED; GS correctness on the console is UNKNOWN.

**Not found in any owner document** (INFERRED present from upstream RADV on GFX10.3 at Mesa 27.0-devel; UNKNOWN until a console capability dump):

- extensions: `custom_border_color` (with `customBorderColorWithoutFormat`), `depth_clip_enable`, `depth_range_unrestricted`, `pipeline_robustness`, `vertex_attribute_divisor` (KHR), `attachment_feedback_loop_dynamic_state`, `pipeline_creation_cache_control`, `shader_float_controls` RTE32, `sampler_mirror_clamp_to_edge`;
- core features: `logicOp`, `geometryShader`, `vertexPipelineStoresAndAtomics`, `occlusionQueryPrecise`, `depthClamp`, `depthBiasClamp`;
- BC formats and D24S8.

`present_wait`/`present_id` depend on the VideoOut WSI: **UNKNOWN**.

### B3. VK_KHR_display specifics (VERIFIED)

- One display and one plane (`Crux2 ps5.patch:21074-21076`).
- Modes: 3840×2160, 2560×1440 and 1920×1080, which VideoOut scales, each at 59.94 Hz, plus 119.88 Hz when `param.json` sets the high-frame-rate bits (`ps5.patch` mode-selection comment around `:21110-21125`; `vulkan-on-radv.md:17-18`, `:60-65`). The skill's "Extent 3840×2160, fixed" is narrower than Crux2's observed mode list; Crux2 is the more detailed record.
- The WSI falls back to 59.94 Hz by itself.
- FIFO only.
- HDR10 is available only through the out-of-band `wsi_videoout_set_hdr10()` patch, not through Vulkan colour spaces (0019/0020 rows).
- A second plane or swapchain is not available, so the DRC must be composited (C3).

### B4. Practices from the owner's titles (VERIFIED)

**RADV disk cache.**

- `MESA_SHADER_CACHE_DIR=<title>/radv-shader-cache`.
- Make the effective group id equal the real one first: "Mesa turns RADV's disk cache off in a process whose real and effective ids differ" (`Crux2/ps5/frontend/ps5_platform.cpp:617-635`).

**Pipeline warm-up.**

- PSFlycast keeps a per-game key list and rebuilds those pipelines at the next start; the driver cache makes each rebuild a disk read (`PSFlycast/shell/ps5/ps5_pipelines.cpp:1-13`).
- Crux2 keeps a list "made ready at its next start" (`ps5.patch` `m_ps5_new_pipelines`).
- Cemu's `_vkpipeline.bin` plus its loading screen is the same idea, already upstream.

**Fast pipelines first.**

- Crux2 builds missing pipelines with `VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT`, then builds the optimised pipeline on a thread and swaps it in.
- "ProsperoEden measured draws waiting 32% less … Needs proper testing" (`ps5.patch` at `GSDeviceVK::PS5CreateTFXPipelineFast`, about `:19050-19125`).

**Compile in the background; never rely on a warm cache for first launch** (`vulkan-on-radv.md:121-130`; `ps5-porting/SKILL.md` "Rules for emulators").

**Threaded recording.** `RADV_THREADED_RECORDING=1` exists, is off by default, and is "not yet measured faster" (`vulkan-on-radv.md:114-119`).

**glslang is already cross-built for the PS5:**

| Title | glslang |
| --- | --- |
| OGBox | 16.6.0, `ps5/tools/build-glslang.sh`, linked in `OGBox/ps5/CMakeLists.txt:29,217-219` |
| PSSwanStation | 16.7.0 (`ps5/CMakeLists.txt:186-205`) |
| PSFlycast | bundled `core/deps/glslang` (`CMakeLists.txt:519-530`) |

**Write budget.** Console writes slow to about 2 MiB/s after about 1.3 GiB, and each `write()` costs about 3.3 ms (`porting-analysis.md:59`).

---

## C. Gap analysis

### C1. Requirement table

Legend:

- **PRESENT-PS5**: verified in a working title or the owner's console records.
- **EXPECTED**: RADV at this Mesa version should expose it; unverified on the PS5.
- **MISSING**: absent or unusable.

| Cemu requirement | Kind | PS5 RADV status | Effect if absent |
| --- | --- | --- | --- |
| Loader `libvulkan.so` via `dlopen` | required | **MISSING by design**; use `vk_icdGetInstanceProcAddr` (PRESENT-PS5, all titles) | must patch `VulkanAPI.cpp` |
| Vulkan ≥ 1.1 | required | PRESENT-PS5 (1.4) | — |
| `VK_KHR_surface` | required | PRESENT-PS5 | — |
| Platform surface ext (Xlib/Win32/…) | required | **MISSING by design**; `VK_KHR_display` PRESENT-PS5 | must patch instance extension list and surface |
| `VK_KHR_swapchain` | required | PRESENT-PS5 | — |
| `VK_KHR_sampler_mirror_clamp_to_edge` | required | EXPECTED | device rejected |
| `independentBlend`, `samplerAnisotropy`, `imageCubeArray`, `occlusionQueryPrecise`, `depthClamp`, `depthBiasClamp` | forced | EXPECTED | vkCreateDevice fails |
| `logicOp` | optional | EXPECTED | logic-op games misrender |
| `geometryShader` | optional | EXPECTED (NGG GS; GS with XFB runs as compute, VERIFIED in patch) | GS games misrender; RECTS via fallback |
| `vertexPipelineStoresAndAtomics` | optional | EXPECTED | streamout games misrender |
| `pipeline_creation_cache_control` | optional, **important** | EXPECTED | no async compile, so stutter |
| `custom_border_color` (no-format) | optional | EXPECTED | wrong border colours |
| `depth_clip_enable` | optional | EXPECTED | logged |
| `depth_range_unrestricted` | optional | EXPECTED | silent |
| `pipeline_robustness` | optional | EXPECTED | global robustBufferAccess (slower) |
| `vertex_attribute_divisor` (KHR) | optional | EXPECTED | shader fallback |
| `attachment_feedback_loop_layout` + `_dynamic_state` | optional | EXPECTED (Crux2 probes layout) | feedback-loop path off |
| `shader_float_controls` RTE32 | optional | EXPECTED | rounding issues logged |
| `present_wait` + `present_id` | optional | **UNKNOWN** (WSI-dependent) | no present-queue limit; previous-frame fence still bounds latency |
| `VK_NV_fill_rectangle` | optional | MISSING (an NV extension; not on AMD; INFERRED) | GS RECTS emulation (already the desktop AMD path) |
| `VK_EXT_filter_cubic` | optional | MISSING (INFERRED) | none |
| `external_memory_host` | optional, unused | PRESENT-PS5 | none (code commented out) |
| `synchronization2` | optional, unused | EXPECTED | none |
| BC1-5 formats | required in practice | EXPECTED (AMD hardware) | no decode fallback |
| D24S8 | optional | UNKNOWN | falls back to D32S8 |
| MAILBOX / IMMEDIATE present | optional | MISSING (FIFO only, PRESENT-PS5) | Cemu falls back to FIFO |
| Host vsync driver (mode 3) | optional | **MISSING** (Windows-only; asserts elsewhere) | hide the option |
| Second swapchain (pad window) | optional | **MISSING** (one display and plane) | DRC through the TV swapchain (C3) |
| Async compute queue | not used | MISSING | n/a |
| Validation layer | optional | none on console | `VK_ERROR_LAYER_NOT_PRESENT` path already handled (`:566-570`) |
| glslang | required lib | PRESENT-PS5 (cross-built in OGBox, PSSwanStation, PSFlycast) | — |

### C2. Exact Cemu changes (minimal, behind `__PROSPERO__`) — INFERRED plan

**1. `Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.cpp`** — a new `#if defined(__PROSPERO__)` block before the `#else` dlopen block:

- `InitializeGlobalVulkan`: the four global commands from `vk_icdGetInstanceProcAddr(NULL, …)`, plus Crux2-style stubs for layers and `vkDestroyInstance`.
- `InitializeInstanceVulkan`: unchanged macro expansion; also re-resolve `vkGetDeviceProcAddr` and `vkEnumerateDeviceExtensionProperties` from the instance.
- `InitializeDeviceVulkan`: unchanged.

**2. `Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h`**

- Exclude the Xlib/XCB/Wayland entries under `__PROSPERO__`. Lines 133-139 are guarded by `BOOST_OS_LINUX || BOOST_OS_BSD`, and the PS5 may count as BSD (INFERRED).
- Add the four `VK_KHR_display` `VKFUNC_INSTANCE` entries.

**3. `Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.cpp`**

- `CheckInstanceExtensionSupport` (`:1532-1546`) and `GetDevices` (`:116-130`): `VK_KHR_display` on the PS5.
- `CreateFramebufferSurface` (`:1683-1698`): a display-plane surface.
- `LinuxBreathOfTheWildWorkaround`: compiled out (check its guard).
- Optionally, PS5 caps on compile threads, and `vkDriverPlCache` writes reduced or disabled (D).

**4. `Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h`** — a declaration for the display-surface helper.

**5. `Cafe/HW/Latte/Renderer/Vulkan/SwapchainInfoVk.cpp`**

- No change is required.
- Optional: ask for more images (Crux2 uses 5).
- Optional: call `wsi_videoout_set_queue_depth` (Crux2 0011), since present_wait may be absent.

**6. `Cafe/HW/Latte/Renderer/Vulkan/VsyncDriver.cpp`** — no change. Hide mode 3 in the PS5 frontend.

**7. `gui/interface/WindowSystem.h`** — add `Backend::Display`, one enum value.

**8. New PS5 frontend files, not edits:**

- a `WindowSystem` implementation;
- renderer creation in place of `VulkanCanvas`;
- RADV environment setup (`MESA_SHADER_CACHE_DIR`, the egid fix);
- linking through `radv-link.sh`.

**9. `util/helpers/helpers.cpp:235-273`** — `GetPhysicalCoreCount` returns the title's 13 usable CPUs, or a configured value.

**10. Build** — `ENABLE_OPENGL=OFF`, `ENABLE_METAL=OFF` (options at `CMakeLists.txt:119-121`); wx off once the PS5 frontend exists (the option is marked "Currently required", `:150`, so that is frontend work for another report).

Not expected to change: `VulkanRendererCore.cpp`, `VulkanPipelineCompiler.cpp`, `RendererShaderVk.cpp`, `VKRMemoryManager.*`, the texture cache, and the decompiler.

### C3. GamePad (DRC) on one swapchain — using what Cemu has

**What exists (VERIFIED, `Core/LatteRenderTarget.cpp:1002-1041`).**

- Without a pad window, the DRC scan buffer is drawn to the TV swapchain when `showDRC` is true.
- `showDRC` is set by `isDRCPrimary`, toggled by Ctrl+Tab or a controller's "screen toggle", or by holding the "show screen" input (`is_screen_active`).
- So **swap mode works with zero renderer changes**: the PS5 `WindowSystem::IsKeyDown` and the input mapping drive it.

**Picture-in-picture or side by side (INFERRED design).**

- `DrawBackbufferQuad` (`Vk/VulkanRenderer.cpp:3250-3324`) already draws into an arbitrary viewport rect of the acquired image. It clears the whole image only when `clearBackground` is set.
- It acquires at most once per frame (`AcquireNextSwapchainImage` returns early if an image is reserved, `:2989-2990`).
- A composite therefore needs only this, in `LatteRenderTarget_itHLECopyColorBufferToScanBuffer` / `copyToBackbuffer`:
  - remember the last DRC `LatteTextureView` and keep it alive with `LatteTC_MarkTextureStillInUse` (`Core/LatteTextureCache.cpp:288`);
  - at TV copy time, draw the TV quad in its rect, then the DRC quad in a sub-rect with `clearBackground=false`;
  - extend `LatteRenderTarget_getScreenImageArea` (`:856-891`) with a PS5 layout option.
- ImGui renders once on the main chain already.
- No new Vulkan objects and no second swapchain. TV and DRC can come from different guest frames: the DRC is usually updated every frame, but the composite uses the most recent one (INFERRED, acceptable).

### C4. RTE hook points (sketch)

RTE borrows the app's device, records into the app's command buffers, and never submits or waits (`/home/user/press5elect/rte/README.md`, VERIFIED).

| RTE call | Hook site in Cemu |
| --- | --- |
| `rte::vk::Host` | after device creation: `m_instance`, `m_physicalDevice`, `m_logicalDevice`, `m_indices.graphicsFamily`. `host.getInstanceProcAddr` = the PS5 ICD entry. `retire` = Cemu's `ReleaseDestructibleObject` queue (`Vk/VulkanRenderer.cpp:3475-3520`), which already frees objects once their command buffer finishes |
| `scheduler.defined(id, hash, desc)` | `VulkanRenderer::texture_loadSlice` (`:3586`), the single upload point after CPU detile/decode (`Core/LatteTextureLoader.cpp:589`). Key: `LatteTexture::texDataHash2` (`Core/LatteTextureCache.cpp:242-266`). Skip textures with `isUpdatedOnGPU` (`Core/LatteTexture.h:153`), which are render targets |
| `scheduler.released(id)` | texture deletion (`LatteTextureVk` destructor / `LatteTextureReadback_NotifyTextureDeletion` area) |
| `scheduler.touched(id)` → substitute view | `VulkanRendererCore.cpp:738-745`, where `info.imageView = imageViewObj->m_textureImageView`. **Caveat:** descriptor sets are cached by state hash (`:600-606`) and invalidated through `textureView->AddDescriptorSetReference`. A swapped-in image must invalidate the cached sets via that same mechanism, or the hash must include the RTE entry (INFERRED) |
| `scheduler.frameEnd(executor)` | once per frame outside a render pass: at the start of `VulkanRenderer::SwapBuffers` (`:3158`) before `SubmitCommandBuffer`, after `draw_endRenderPass()`, into `m_state.currentCommandBuffer`. The single ring means RTE's GPU time adds to the frame (OGBox measurement, `handover.md:445-460`, VERIFIED) |

BC1-3 textures stay compressed in RTE (VERIFIED, README), which matches Cemu's native BC images.

---

## D. Performance-relevant facts (no speculation beyond labelled items)

**Blocking points (VERIFIED, §A4).**

1. Previous-frame fence at every present (`:3089`).
2. `GX2DrawDone` → full sync of readbacks and queries, forced on Vulkan regardless of the `gx2drawdone_sync` setting (`GX2_Event.cpp:220-224`).
3. Synchronous pipeline compiles for "essential" draws and for all draws when `async_compile` is off or `pipeline_creation_cache_control` is missing.
4. `PreponeCompilation` of shaders on the GPU thread.
5. `vkDeviceWaitIdle` on swapchain recreation and ImGui buffer growth.
6. Blocking CPU surface copies.

**Settings.**

- `async_compile` (default on, `CemuConfig.h:448`).
- `vk_accurate_barriers` (default on, `:458`; used at `VulkanRendererCore.cpp:1235`).
- `gx2drawdone_sync` (default on; for Vulkan only the extra wait is optional).
- `vsync` (0..3).
- Graphic packs for resolution.

**Owner practices that apply (VERIFIED where cited in B4).**

- Set `MESA_SHADER_CACHE_DIR` and fix the egid, or the RADV disk cache is off.
- Use the release RADV archive, not debug, which compiles 5-6× slower (`vulkan-on-radv.md:101-104`).
- Use the newest proven Mesa series (OGBox 0025 / PSSwanStation), and test each game's first start with an empty cache. Re-checking the cold-cache hang is mandatory: the HOLD history shows it is the known failure mode.
- Crux2's fast-pipeline approach maps onto Cemu's `PipelineCompiler::Compile` flags. It is an experiment: Crux2 itself says "needs proper testing".
- The RADV spin and sleep wait knobs (0009) affect Cemu's fence waits.

**NVMe writes (VERIFIED code).**

- Cemu keeps four caches. `shaderCache/driver/vk/<tid>.bin` is rewritten whole every time it changes (after about 15 s), duplicating RADV's own disk cache.
- The owner's preference to limit internal-drive writes argues for disabling or throttling that one on the PS5. Keep the transferable caches, which are append-only and needed for warm-up.
- Whether the PS5 RADV `vkGetPipelineCacheData` contents are redundant with `radv-shader-cache` is INFERRED (yes for ACO binaries) and should be confirmed by a log-size comparison.

**Threads (INFERRED).** Upstream would start up to 8 pipeline, 2 shader and up to 8 cache-loading threads on a 13-CPU title. Cap them, and leave the PPC recompiler and GPU threads uncontended.

**Submits.** At least 2–3 `vkQueueSubmit` per frame, plus one per 300 draws (VERIFIED). The cost per submit on the AGC path is UNKNOWN; measure it.

---

## E. Console tests that decide the open items

1. A capability dump on the console: every extension and feature in C1, the formats (BC1-5, D24S8), memory heaps, and `present_wait`.
2. Display surface create, destroy and recreate; swapchain with `TRANSFER_DST` usage; FIFO pacing at 59.94 and 119.88 Hz.
3. A cold-cache first boot of 3-4 heavy titles (test codes in TESTING.md) on the chosen Mesa series: hang check, then skipped-draw and stall counts with `async_compile` on.
4. GS-using games (RECTS, other GS) rendering correctly on NGG GS.
5. `GX2DrawDone` wait time per frame and submit count per frame from a boot log, in the owner's Crux2-style detailed log.
