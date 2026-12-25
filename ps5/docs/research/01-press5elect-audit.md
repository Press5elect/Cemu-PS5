# 01 – Audit of the owner's PS5 homebrew projects, for a native Cemu port

Scope: read-only audit of the local checkouts under `/home/user` (state of 2026-12-20) plus the skill references of the
owner's stack. Method: README/docs/ps5 dirs/build scripts first, then the code paths. Every claim carries a file path
(with line where I have one). **[V]** = seen in a file; **[I]** = inferred; **[D]** = documented by the owner's docs but not
re-verified by me (hardware behaviour I cannot test here). Dates are from `git log -1` of each checkout.

## 0. Read this first: limits of this audit

* **The platform layer itself is not in the sandbox.** `PS5_PayloadSDK` (`ps5platform/*.h`), `PS5_Vulkan`, `PS5_Mesa`,
  `PS5_VulkanTemplate`, `PS5_VKHomebrewUI` are not checked out anywhere under `/` [V: `find / -name exec.h -path '*ps5platform*'` empty]. The
  `ps5platform` API is therefore known from (a) the skill docs
  (`/root/.claude/plugins/synced/893643f0-…/ps5-homebrew/skills/ps5-homebrew/references/platform-layer.md`, `stack.md`,
  `platform-contracts.md`; `ps5-porting/…/memory-and-jit.md`, `files-and-io.md`) and (b) its call sites in the titles below. `PROBE.md` (measured
  numbers) was not available; all numbers quoted from it are second-hand **[D]**.
* **Nothing here was run on a PS5.** Performance statements are the owner's, quoted with their source.
* Firmware: **no firmware version number is documented in any README/doc I read.** Requirement is "jailbroken PS5 with kstuff" +
  a launcher such as ShadowMountPlus (`Crux2/README.md:84-88`; `PSSwanStation/README.md:57`; `PSFlycast/README.md:105`), `requiredSystemSoftwareVersion` = 0 in
  `Crux2/ps5/sce_sys/param.json`. SDK is `ps5-payload-dev/sdk` v0.42 → v0.45 + the owner's fork (below).

## 1. Project inventory (what each is, newest commit, relevance to Cemu)

| Project | What | Last commit | Relevance |
|---|---|---|---|
| **Crux2** | PCSX2 (x86-64 EE/VU/IOP recompilers, Vulkan GS) as PS5 title `PPSA99249`, v1.0.28 | 2026-12-15 | **Highest.** Closest analogue: x86-64 JIT emulator + Vulkan renderer, fastmem, patch-over-upstream model |
| **PSFlycast** | Flycast (SH4 x86-64 dynarec + Vulkan) `shell/ps5/`, v1.4.5 | 2026-12-16 | High: second JIT+fastmem+Vulkan port, newest driver series, pipeline warm-up, UI source for Crux2 |
| **PSSwanStation** | SwanStation/DuckStation (MIPS recompiler, Vulkan), build 31 | 2026-12-15 | Medium: newest consolidated Mesa patch series, UI toolkit `PS5_VKHomebrewUI`, release workflow |
| **OGBox** | hakuX (Xbox, x86 guest run natively) v1.1.4 | 2026-12-17 | Medium: write broker, elevation, HDR10, RTE adapter, newest Mesa 0025; **no FSR4 (see §9)** |
| **RTE** | Texture upscaling engine for any Vulkan app (static lib) | 2026-12-13 | Medium: optional enhancement; API borrows the app's device/cmdbufs |
| **LCS** (`press5elect/LCS`) | GTA LCS mobile loader, Dynarmic A32/A64 JIT, Zink/RADV | 2026-12-17 | Medium: smallest clean example of JIT cache + 4 GiB guest window + PC/PS5 split |
| **PSGopher** | Gopher64 N64 (Rust, interpreters + parallel-rdp Vulkan compute) | 2026-11-30 | Low (see §10) |
| **PSWin** | PS5_VulkanTemplate-based title (Sascha Willems base + UI kit) | 2026-12-15 | Reference for the *template* layer only |
| **PS5_RexGlue** (+ `PS5-Xbox360-Recomps`) | ReXGlue/Xenia-derived Xbox 360 runtime with Vulkan GPU command processor on RADV | 2026-11-06 | **Unexpectedly relevant**: the only Xenia-style *guest-GPU-command-stream→Vulkan* renderer on PS5 (closest to Cemu's Latte renderer); **holds the FSR4** |
| PS5_Crux2Recomp, hakuX-native, dsp56300 | PS2Recomp kit / paraLLEl-GS; Android hakuX; DSP56300 Rust crate | – | Lower priority. No shared platform layer found in them. PS5_Crux2Recomp supplies paraLLEl-GS sources to Crux2 only |

None contains a copy of `ps5platform`; all consume it through the pinned SDK fork (§2).

## 2. PS5 platform

### 2.1 Where the platform layer comes from, how it is pinned [V]
* Each title has `ps5/tools/setup-sdk.sh` with `sdk_revision=<sha>`, which exports `../PS5_PayloadSDK` (mihawk-99 fork of `ps5-payload-dev/sdk`) at that revision and runs the fork's `platform/tools/setup-sdk.sh`:
  `Crux2/ps5/tools/setup-sdk.sh:32` → `88d6e41` (over upstream v0.45); `PSGopher/ps5/tools/setup-sdk.sh:22` → `88d6e41`; `LCS/ps5/tools/setup-sdk.sh:27` → `3345cde` (v0.45);
  `PSWin/ps5/tools/setup-sdk.sh:22` → `611893fc25ef`; `OGBox/ps5/tools/setup-sdk.sh:24` → `e105cf6` (note: Crux2's own history calls `e105cf6` part of a *reverted* round, `Crux2/docs/dev/building.md` "Pins"). PSSwanStation/PSFlycast use `3345cde` (`PSFlycast/shell/ps5/docs/dev/building.md`, pins table).
  **I cannot order `611893f` vs `88d6e41` without the SDK repo** – the PSWin pin is the most recent *template* build (2026-12-14).
* Sibling-checkout convention: `../PS5_Vulkan`, `../PS5_Mesa`, `../PS5_PayloadSDK`, each overridable by env (`Crux2/docs/dev/building.md` "What sits beside this repository"). `Crux2/ps5/tools/bootstrap.sh:49` pins `vulkan_revision=7f492b4c6f67`.
* Source-freshness gate: `Crux2/ps5/tools/check-sources.sh` (git ls-remote of every upstream; run first by `build.sh`); `LCS/tools/fetch-deps.sh --check`.

### 2.2 Startup / splash / exit [V]
* `Crux2/ps5/src/platform.c:47-56` `platform_init`: `ps5_klog_capture_stderr(prefix)` then `sceSystemServiceHideSplashScreen()`.
* `Crux2/ps5/src/platform.c:82-90` `catchReturnFromMain`: `fflush`, `sceSystemServiceLoadExec("exit", NULL)`, then sleep-loop. Never `exit()` (SIGSYS) – documented in `platform-contracts.md`. Weak hook lives in PS5_Vulkan's `tooling/native/app_crt.cpp` **[D]**.
* Titles with their own CRT (`PSFlycast/shell/ps5/runtime/ps5_crt.cpp`, `PSSwanStation/ps5/runtime/ps5_crt.cpp`, `ps5-title.ld`) call `ps5_fp_ieee()` at start (`ps5_crt.cpp:93`).

### 2.3 Sandbox escape / elevation [V]
* `Crux2/ps5/elevation/{elevation.cpp,elevation.hpp,protocol.hpp,payload/main.cpp}` – from BlackBearReloaded's `ps5-native-app-boilerplate` (GPL-3.0-or-later). Client `elevation::request(Capability::filesystem, "/app0/sandbox-elevator.elf")` connects to the payload loader (elfldr) on **127.0.0.1:9021** (`elevation.cpp`, `submit()`), the helper elf then edits the process ucred/`fd_rdir/fd_jdir` so `/mnt/usb*` and `/mnt/ext*` become visible. Status codes incl. `ok_unbalanced` (`protocol.hpp`). Called from `Crux2/ps5/frontend/ps5_platform.cpp` (`s_elevation_status`, line 62).
* Only needed for USB; title folder, `/data`, internal/M.2 (`/mnt/ext0`, `/mnt/ext1`), SMB/NFS work without it (`Crux2/README.md:90`; storage list `ps5_platform.cpp:830-884`). Same helper copied in OGBox, PSGopher, PSSwanStation (`ps5/elevator/`).
* Failure mode is soft: title still starts, USB just absent (`Crux2/README.md:90`).

### 2.4 Packaging [V]
* Output `dist/<TITLE_ID>/`: `eboot.bin`, `sce_sys/{param.json,icon0.png,pic0.dds,pic1.dds}`, `sce_module/libc.prx`, helpers (`sandbox-elevator.elf`, `write-broker.elf`), resources (`Crux2/docs/dev/architecture.md` "The build's output").
* `Crux2/ps5/tools/link-title.sh`: `radv_link_recipe` (sourced from PS5_Vulkan `tools/radv-link.sh`, line 124) → lld link (llvm-pie.elf, line ~268) → `ps5-native-tool link` (line 297; `--stub libSceAgc.so --stub libSceAgcDriver.so --module-sdk 0x02000009 --companion-sdk 0x08050001`) → `ps5-native-tool self --sign --magic 0x1D3D154F` (line 306) → `sha256sum --check libc.prx.sha256` (line 312).
* `param.json`: `titleId PPSA99249`, `attribute 536870912` (=0x20000000, HDR10), `attribute3 524352` (=0x80040, 120 Hz request), `contentVersion 01.028.000` bumped per release (`releasing.md`).
* Toolchain: host clang ≥18 driven by `PS5_Vulkan/tooling/prospero-clang18` with `-femulated-tls -fno-plt -fno-stack-protector -fdenormal-fp-math=ieee` + `-fno-omit-frame-pointer` **[D: toolchain.md]**. **LLD ≥ 21 required** or weak thread-local init refs become imports and the native tool refuses (`Crux2/docs/dev/building.md` "The link needs LLD 21"; 2026-12-07 build used clang/lld 23.1.8).
* Cross-built third-party libs: CMake toolchain file pattern `PSSwanStation/ps5/toolchain.cmake`, `PSFlycast/shell/ps5/ps5-toolchain.cmake`; dep script `Crux2/ps5/tools/build-deps.sh` (libsmb2, curl, OpenSSL, libvpx…).

### 2.5 Threads [V]
* Stack: `PSFlycast/shell/ps5/ps5_threads.cpp` replaces the SDK's pthread wrap (`ps5-link.sh:95-104` `--wrap=pthread_create`) – 2 MiB stack from libkernel, **inherits the creator's MXCSR** (`ldmxcsr` in `trampoline`), runs C++ thread_local destructors (`ps5p_run_thread_destructors`). PSSwanStation has the same (`ps5/src/ps5/threads_ps5.cpp`).
* Affinity: `cpuset_setaffinity(CPU_LEVEL_WHICH, CPU_WHICH_TID, …)` trying set sizes 8/16/sizeof (`Crux2/ps5/frontend/ps5_thread_layout.cpp:32-68`; copy in `LCS/ps5/src/thread_layout.c`). Title may use logical CPUs 0‥12 (`kTitleMask = 0x1FFF`, `ps5_thread_layout.h:20`; 2n/2n+1 = one core). Layout: EE, VU, GS threads each on its own core, sibling hardware threads left empty, everything else confined to the leftover CPUs (header comment `ps5_thread_layout.h`). Also `PCSX2`'s own `ThreadHandle::SetAffinity` → `scePthreadSetaffinity` (`PS5Threads.cpp:161-169`).
* Priority: `scePthreadSetprio` resolved at run time by NID (`ps5_priority.cpp:33-35`) – not imported (a missing export would stop the title launching).
* Runtime function lookup by NID: `PS5SystemModules::FindFunction(module, name, nid)` (`Crux2/ps5/frontend/ps5_keyboard.cpp:132-172`, scans module handles incl. 0x2000-range) – the established way to use SCE functions that are not safe to link statically. **Reusable as-is for Cemu** (gyro, adaptive triggers, etc).
* TLS is emulated (`__emutls`): hot per-thread state should not be `thread_local` **[D]**.

### 2.6 Firmware/build assumptions worth carrying
Only exported functions; no raw syscalls; no firmware material (`platform-layer.md` "Rules the layer keeps"). Sandbox hides `/mnt/*`; `access()`/`statvfs`/dir family are supplied by the platform layer.

## 3. Vulkan / RADV

### 3.1 How RADV is built and linked [V/D]
* Link recipe: `PS5_Vulkan/tools/radv-link.sh` (`radv_link_recipe`, `radv_link_flags`, `radv_link_inputs`) – `--whole-archive` of `libvulkan_radeon.ps5.a`, `--wrap=malloc…` to platform heap, `--wrap=pthread_create`, `--defsym name=ps5_name` for libc gaps **[D: vulkan-on-radv.md]**; Crux2 adds its own binds (`link-title.sh:153-160`).
* No loader: `vk_icdGetInstanceProcAddr` is the only entry. Crux2: `Crux2/ps5/patches/pcsx2/ps5.patch` hunk `VKLoader.cpp` (`Vulkan::LoadVulkanLibrary` under `__PROSPERO__`, patch line ~20824) fills PCSX2's function table from it and stubs `vkEnumerateInstanceLayerProperties`. Templates use volk with `volkInitializeCustom(vk_icdGetInstanceProcAddr)` **[D]**. Cemu already uses volk-style loading (`Cemu/src/Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.cpp`) **[I]** – adaptation is small.
* Driver patch sets (Mesa version actually built):
  * **Crux2**: `ps5/patches/mesa-27/` 0001-0024 (README table) = PS5_Mesa at PS5_Vulkan's pin `1ba9874` + `0012-mesa-27.0-devel` (Mesa main `0618bfe0ffb`, 2026-10-31, a 59 MB `git diff --binary`). **`mesa-27/HOLD` freezes it there**: the 2026-11-15 refresh (`aead7293cfd`) "hung the GPU at a game's first start" (cold shader cache). Applied via `ps5/tools/build-radv-crux2.sh`, which makes local branch `crux2-radv`; `build.sh` does **not** rebuild RADV (`building.md` "RADV").
  * **OGBox**: `ps5/patches/mesa-27/` 0001-0026; `0025-mesa-main-2026-11-20-and-later-fixes.patch` merges Mesa main to `05eb1dc97c0` (2026-11-20) + 20 picked fixes to `afec8ff3038` (2026-11-28), and its README explains the hang: ACO used the null SGPR as destination when `has_gfx101_hazards` is set; OGBox adapts it (README lines ~74-90). So **the HOLD in Crux2 is stale – OGBox's 0025 is the fix** [V: OGBox `ps5/patches/mesa-27/README.md`].
  * **PSSwanStation** `ps5/patches/PS5_Mesa/0001-0020` (base `75238ae4db32` = PS5_Mesa main 2026-11-17) and **PSFlycast** `shell/ps5/mesa/` (byte copy, `build-radv-psflycast.sh`, `EXPECTED_TREE`) – the **newest consolidated series** (includes Crux2 0001-0004/0009-0017/0021-0024, OGBox 0025/0026, PSFlycast VRR). LCS: `ps5/patches/mesa`, `ps5/tools/build-mesa.sh` (Zink/ps5gl).
  * Incompatibility to know: OGBox `0018` (back large buffers with several direct-memory ranges) and Crux2 `0023` (top-down direct memory) touch the same allocator and do not both apply (OGBox `mesa-27/README.md`: "Crux2's 0023 is not taken").
* PS5-specific winsys lives in `PS5_Mesa: src/amd/vulkan/winsys/ps5/` and `src/vulkan/wsi/wsi_common_videoout.c` (VideoOut WSI) **[D]**; file/function names seen via Crux2 patches (`radv_ps5_buffer_create`, `radv_ps5_direct_allocate`, `radv_ps5_cpu_zero_streamed`, `wsi_videoout_set_queue_depth`, `wsi_videoout_set_hdr10`, `wsi_videoout_take_wait_stats`).
* GPU identity: reports "PlayStation 5 GPU (RADV NAVI21)", Vulkan 1.4 **[D]**; GC 10.1.3 hardware bugs are worked around in ACO/RADV via `has_gfx101_hazards` (Crux2 `0014`).
* **No async compute**: compute/transfer queue families exist but all submissions go to the single graphics ring via `sceAgcDriverSubmitDcb`; `sceAgcDriverSubmitAcb` probe designed, not run (`OGBox/docs/dev/handover.md:470-476`).
* `RADV_THREADED_RECORDING`: driver default off (`vulkan-on-radv.md`), but **Crux2 defaults its setting to ON** (`Crux2/ps5/frontend/ps5_host.cpp:2498-2506`, `GetBaseBoolSettingValue("PS5","ThreadedRecording", true)`); Mesa patches 0002/0010 make `vkCmdPushDescriptorSet` queue instead of stall and cut clock reads.

### 3.2 VK_KHR_display swapchain [V]
`Crux2/ps5/patches/pcsx2/ps5.patch`, `VKSwapChain::CreateDisplaySurface` (hunk ~line 20960-21080): `vkGetPhysicalDeviceDisplayPropertiesKHR` → modes (3840x2160, 2560x1440, 1920x1080, each 59.94 and – if `param.json attribute3` says so – 119.88 Hz) → pick by wanted height / refresh → `vkGetPhysicalDeviceDisplayPlanePropertiesKHR` → `vkCreateDisplayPlaneSurfaceKHR` (identity, opaque). **Five images, queue depth 2 while keeping up, 3 when late** via `wsi_videoout_set_queue_depth` (same hunk; Mesa 0011). Env bridge: `PS5_VIDEOOUT_PARAM_JSON`, `PS5_VIDEOOUT_59HZ`, `PS5_VIDEOOUT_VRR` (`ps5_host.cpp:2587-2595`). `PSFlycast/core/rend/vulkan/vulkan_context.cpp:207-335` is an independent second implementation (`ps5display::` namespace, VRR report). Newer than Crux2's: PSFlycast/PSSwanStation (they carry 0015-0017 refinements, 0020 timed open).

### 3.3 Command buffers, submission, sync, GPU utilisation [V unless marked]
Patterns actually found:
1. **Threaded recording** (above).
2. **Acquire/queue-depth control** (Mesa 0011) + **acquire wait statistics** (0022; reasons: vblank / GPU / full queue / images held) logged in test windows `acquire:` (`Crux2/docs/dev/debugging.md`). Evidence: PCSX2 patch comment – with 3 of 4 images, Black's heaviest scene at 4x had the GS thread waiting in acquire 5.5% of its time (`VKSwapChain.cpp` hunk comment).
3. **Zombie buffers** (Mesa 0007, 0024): a destroyed buffer's memory is held until the GPU has passed the destroy, reaped before each allocation, waits ≤2 s if allocation fails.
4. **GPU waits: spin 1500 µs then sleep 1000 µs**, env `RADV_PS5_WAIT_SPIN_US/SLEEP_US` (0009; `ps5_host.cpp:2527-2537`).
5. **Memory placement**: `RADV_PS5_TOP_DOWN` (0023, small pieces from top 1 GiB, to stop fragmentation at 8x; Crux2 default on `ps5_host.cpp:2518-2526`); `RADV_PS5_STREAM_ZERO` non-temporal zeroing (0021: "radv_ps5_cpu_flush alone took 18.7% of the graphics thread's samples when a 41 MB render target was created"; default on `ps5_host.cpp:2510-2517`).
6. **Pipelines built fast, optimised behind** (`GSDeviceVK_PS5.cpp`, in ps5.patch: `PS5Optimiser`, `PS5CreateTFXPipelineFast`, `VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT`, `[PS5] FastPipelines` default true). Source comment: "ProsperoEden measured draws waiting 32% less for pipelines from a cold cache" – **a claim in a code comment, not reproduced here; the code is marked "Needs proper testing"**.
7. **Per-game pipeline warm-up lists**: Crux2 `cache/pipelines/<serial>.bin` (selector structs, header names the shader + selector size; re-made ahead of need ≤3 ms/frame; `GSDeviceVK_PS5.cpp`, `PS5WarmQueue`); PSFlycast `pipeline_warm.h` + `shell/ps5/ps5_pipelines.cpp` (`<root>/data/pipelines/<game id>.txt`, 14 numbers per line). Both rely on RADV's disk cache making rebuilds cheap. **Directly applicable to Cemu's shader/pipeline stutter**; the two designs differ (Crux2 binary + version-keyed; PSFlycast text); Crux2's is newer (2026-12-15 vs 12-16 are same week; Crux2 notes "since v1.4.0 not keyed on build" – i.e. it adopted PSFlycast's idea).
8. **RTE "after the frame"** (OGBox `NC_HLE_TEXUP_SIDE`, `handover.md:480-`): moved upscaling out of the frame cmdbuf so the presenter's timeline wait does not include it – an explicit avoid-sync pattern.
9. **GPU timing**: timestamp queries per section (`vkCmdWriteTimestamp`, ps5.patch ~19391-19473; `PS5Sections*`), test-window `FD`/GPU ms figures.
10. **Render-target options** with measured notes: `PS5RTNoCompression` default on ("games played ran better", owner decision 2026-11-26, `open-work.md`), ROV on = 98% vs 91% speed for one title at 6x, GS thread split 2 = 100% vs 99% (`Crux2/docs/dev/open-work.md:250-310`). These are owner console observations **[D]**; the investigation notes they cite are not in the repo.
11. `VK_EXT_external_memory_host` import used for paraLLEl-GS (ps5.patch ~18217) – evidence the extension exists on the PS5 RADV.

Extension evidence for Cemu's needs: `PS5_RexGlue/src/ui/vulkan/vulkan_device.cpp:200-262` enables `EXT_custom_border_color`, `EXT_robustness2`, `EXT_shader_stencil_export`, `EXT_memory_budget`; `PS5_RexGlue/src/graphics/vulkan/shared_memory.cpp:26-57` tries sparse buffers (`vulkan_sparse_shared_memory`, with non-sparse fallback). **Whether they are *reported* on the console is not shown in any file**; `PS5_Vulkan/docs/CTS_GAPS.md` (the authoritative list) is not available. `VK_EXT_transform_feedback` (Cemu's geometry/stream-out path) – **no file in these repos mentions it for PS5**; must be probed.

### 3.4 Pipeline cache / shader cache persistence
* RADV's own disk cache: `MESA_SHADER_CACHE_DIR=<title>/radv-shader-cache` set in `Crux2/ps5/frontend/ps5_platform.cpp:633-639` (plus `TMPDIR`); Mesa 0013 fixes the cache index being mapped over a reserved range (MAP_FIXED refused → cache silently off).
* App-level `VkPipelineCache` serialisation: FSR4 in RexGlue (`vulkan_presenter.cpp:2877-3040`, `Cache/fsr4-pipelines.bin`). RTE: `RteVkHost::pipeline_cache` optional; OGBox deliberately passes none ("no NVMe writes", `handover.md:777`).
* PCSX2's own SPIR-V/shader cache: PS5 build links shaderc statically (`VKShaderCache.cpp` hunk, `dyn_shaderc::Open`) because a title cannot dlopen.

## 4. CPU / JIT

| Need | Crux2 | PSFlycast | LCS (Dynarmic) | OGBox |
|---|---|---|---|---|
| Exec memory | `ps5_exec_alloc(&request{bytes,address,flags=PS5_EXEC_FIXED}, &region)` mapped **inside a reserved range**, RWX (`PS5HostSys.cpp:242-256`, `Map()`) | `ps5_exec_allocate(size, near_ptr)` RWX within ±2 GiB of core code (`core/linux/posix_vmem.cpp:262`); blocks cached and reused across games (`release_jit_block`) | `ps5_exec_allocate(size, (uintptr_t)this)` in Xbyak `CustomXbyakAllocator`, `useProtect()=false` (`LCS/ps5/patches/dynarmic/0001`) | guest exec via `ps5_shm_map(... PS5_SHM_EXEC)` after map (`hakux ps5.patch` vmhost.c ~43949) |
| W^X? | No: RWX direct memory; `PS5_EXEC_FIXED` + `sceKernelMprotect` only if the requested mode is not RWX (`PS5HostSys.cpp:253-255`). Asking for PROT_EXEC at mmap time is refused; mprotect costs ~26 µs **[D]** | same | same (`useProtect false`) | n/a |
| Dual mapping | **Not used**; single RWX | single RWX | single RWX | – |
| Near-code constraint | `ReserveNear()` (lines 90-115) walks 64 MiB steps within `NEAR_REACH=0x7c000000` of `&SharedMemoryMappingArea::Create`, avoiding GPU window `0x200000000-0x300000000` | via `ps5_exec_allocate` near arg | same | – |
| Guest RAM / fastmem | `ps5_shm_create` object + `ps5_shm_map(... PS5_SHM_FIXED)` views into a `ps5_vrange_reserve`d area, `PS5_SHM_KEEP_RESERVED` on unmap (`PS5HostSys.cpp:132-296`); **16 KiB host pages** (`OVERRIDE_HOST_PAGE_SIZE`; PCSX2's vtlb coalescing path "as on Apple Silicon", file header) | 512 MiB window + FPCB + SH4 ctx as 64 KiB `ps5_shm` units mapped on first touch (`posix_vmem.cpp:47-77,118-126,225`); `static_assert(PAGE_SIZE==16384)` | **4 GiB guest window**: `ps5_vrange_reserve(kWindow=1<<32, nullptr, 1<<32)` (fallback 2 MiB align), then `ps5_vrange_commit` in 1 MiB steps (`LCS/src/core/memory.cpp:133-140,60-70`) | `ps5_vrange_reserve_at(lo,len)` guest ranges; **title's `libc.prx` sits at 0x80000000 and "a read of it ends the process"**; "the PS5 does not honour MAP_EXCL: a fixed map replaces what is there" (vmhost.c header) |
| Fault handler | `sigaction(SIGSEGV/SIGBUS, SA_SIGINFO\|SA_NODEFER\|SA_ONSTACK)`, `uc_mcontext.mc_rip`, `mc_err & 2` = write (`PS5HostSys.cpp:309-343`); includes `<ps5platform/context.h>` (build refuses a non-fork SDK); unhandled → `CrashHandler::CrashSignalHandler` | `fault_handler` (`core/linux/common.cpp:46-98`) chains to `next_segv_handler`/`next_bus_handler` | – | OGBox patches `mxcsr &= 0xFFFF` before signal return (hakux ps5.patch ~40392) |
| Self-modifying code | vtlb write-protect with 16 KiB pages needed fixes (ps5.patch `vtlb.cpp`: reverse-map bug, `Cpu->Clear(..., __pagesize/4)`, only-main-RAM guard) | `bm_RamWriteAccess` | – | – |

Notes:
* **MXCSR/FTZ-DAZ**: console starts threads at `0x9fe0` (FTZ+DAZ). Solutions: PSFlycast/PSSwanStation call `ps5_fp_ieee()` in their CRT and pass MXCSR to children (`ps5_threads.cpp`); LCS calls `ps5_fp_ieee()` per guest thread (`LCS/src/hle/pthread.cpp:234`); OGBox keeps `ncn_host_mxcsr = 0x1F80`. **I found no explicit MXCSR handling in Crux2's own frontend sources** [V by grep of `Crux2/ps5`]; PCSX2's recompilers set their own state, so this works there but a Cemu port must set it (Cemu's x64 backend assumes IEEE; **[I]**).
* Instruction set: console CPU is Zen 2 (`-march`/`cpu=znver2` in FFmpeg build **[D toolchain.md]**) – AVX2 yes; Crux2 builds PCSX2 with `-DDISABLE_ADVANCE_SIMD=OFF` (`build.sh:134`).
* Sandbox "exec-by-mprotect on .text refused": core's own `.text` cannot be given execute, so code caches must be allocated (Flycast comment, `posix_vmem.cpp` header).
* Cemu's current code (for adaptation, other agents cover it): `PPCRecompilerX86_allocateExecutableMemory` takes 4 MiB RWX blocks from `MemMapper::AllocateMemory(nullptr, …, P_RWX)` (`Cemu/src/Cafe/HW/Espresso/Recompiler/BackendX64/BackendX64.cpp:1343-1357`) and the 4 GiB space is `MemMapper::ReserveMemory(nullptr, 0x100000000, P_RW)` (`Cemu/src/Cafe/HW/MMU/MMU.cpp:133`); Cemu's POSIX fault handler is `Common/ExceptionHandler/ExceptionHandler_posix.cpp` and uses `uc_mcontext.gregs[REG_RIP]` (line 99) – all three need the PS5 equivalents above **[I]**.

## 5. GPU resources / memory

* Two pools (**[D]** `memory-and-jit.md`): *flexible* (plain `mmap`/libc heap; ~403 MiB free at start per `LCS/…/dynarmic/0001` message) vs *direct* (~12 GiB shared with GPU). Everything big goes to direct. POSIX shm views are charged to flexible – hence `ps5_shm`.
* Malloc wrapping: link recipe `--wrap=malloc…` → `ps5_heap_*` dlmalloc mspaces, an arena per allocating thread up to 8 (`platform-layer.md`). Crux2 trims the heap after a game in PSFlycast (`ps5::trimHeap`, `vulkan_context.cpp:1335`).
* Budgets: `Crux2 ps5.patch PS5LogMemory`; Mesa memory budget extension reports process use of the pool (PSSwanStation patch README: "VK_EXT_memory_budget from what the whole process holds of the pool"); the Vulkan driver's GPU window is `0x200000000-0x300000000`; unplaced mappings can land there, so **every mapping must be placed** (`PS5HostSys.cpp:41-45,54-55`).
* Memory pressure evidence: at 8x PCSX2 ran out of direct memory from fragmentation → Mesa 0023/0024 (patch README text, `mesa-27/README.md`).
* `PS5SharedTargetMemory`: render targets share VMA blocks (ps5.patch `GSDeviceVK.cpp`).

## 6. Input

* Pad: `sceUserServiceInitialize/GetInitialUser/GetLoginUserIdList`, `scePadInit`, `scePadOpen(user,0,0,NULL)` with 10×100 ms retry, `scePadGetHandle`, `scePadRead`, `scePadClose`, `scePadSetVibrationMode` (mode 2 = compatible two-motor), `scePadSetVibration`, `scePadSetLightBar` (`Crux2/ps5/src/platform.c:23-45` and `Crux2/ps5/frontend/ps5_input_source.cpp`).
* **120-byte sample struct** with motion & touch fully decoded (`ps5_input_source.cpp:89-115`): `buttons`, sticks/triggers, `orientation[4]`, `acceleration[3]`, `angular_velocity[3]` (rad/s, offset 40), `touch_count` (offset 52) + 2 touch points {x,y,id}, `connected` @0x4c, `timestamp_us` @0x50 with `static_assert`s. The simpler decode in `src/platform.c:98` (template) only keeps buttons/sticks – use the frontend one.
* **Motion**: `scePadSetMotionSensorState` (NID `clVvL4ZDntw`) and **adaptive triggers** `scePadSetTriggerEffect` (NID `2JgFB2n9oUM`) are looked up at run time via `PS5SystemModules::FindFunction` because the module may not export them (`ps5_input_source.cpp:372-405`). Orientation filter: `PS5AimLogic::Grip`/`steady.Feed(angular_velocity, acceleration, timestamp)` (`ps5_input_source.cpp:848-865`, `ps5_aim_logic.h`) – a ready gyro-aim/“steady aim” implementation, relevant to Cemu GamePad/Wiimote motion.
* **Touchpad**: click only used as Back/Start by left/right half (`:727-750`); finger coordinates are read and available. Cemu's GamePad touch screen emulation would need a mapping – not present in any title **[I]**.
* Names are presented as SDL controller names so PCSX2 profiles carry over (`ps5_input_source.cpp` header) – the same trick (expose SDL-compatible bindings) would fit Cemu's `InputManager` **[I]**.
* Other: USB pads (`ps5_usbpad*.cpp`), PS Move as GunCon (`ps5_move_source.cpp`), USB keyboard/mic via module-handle lookup (`ps5_keyboard.cpp`, `ps5_mic.cpp`, `sceAudioInOpen/Input/Close`).
* `0x80000000` button bit = shell owns the pad: ignore the sample (`platform-contracts.md`).
* Motion: **no verification of motion values on hardware is documented** beyond owner use of "steady aim" in PCSX2 light-gun mode; treat as [D].

## 7. Audio

* `sceAudioOutInit`; `sceAudioOutOpen(user=0xff, type=MAIN(0), index=0, grain, 48000, format)` with `grain` = 256 frames (5.3 ms) up to 2048 in steps of 256, formats S16 stereo or S16 8-channel (`Crux2/ps5/frontend/ps5_audio_stream.cpp:49-65,321-345`); falls back to stereo/256 if refused. **One port + one worker thread per stream blocking in `sceAudioOutOutput`, which paces it; PCSX2's `AudioStream::ReadFrames` supplies frames** (header comment, lines 1-25). 48 kHz only on the main port. 44.1 kHz is linearly interpolated. The 8-channel path "has not been heard on a console" (header comment) – unverified.
* Template version: `Crux2/ps5/src/platform.c:379-430` `audio_main/audio_start/audio_stop` ring + thread.
* Dead-output handling: sleeps 5 ms on a failed write (`:293,302`). UI sound mixing into game stream (`PS5UIAudio::MixIntoGame`).
* PSFlycast `ps5_audio.cpp`, LCS `ps5/src/audio_ps5.cpp` (OpenAL Soft loopback → pull model, `LCS/ps5/CMakeLists.txt`).
* Cemu fit: its audio backends (`Cemu/src/audio/`) need a new `AudioAPI` implementation pulling at 48 kHz, 256-frame grains **[I]**.

## 8. Filesystem, write throttling, NVMe wear

* Paths: `/app0` = `/data/homebrew/<TITLE>`; data dir `/data/crux2` if present/writable (`ps5_platform.cpp:52,707-732`), alt `/mnt/usb<n>/crux2-data`; internal `/mnt/ext0`, M.2 `/mnt/ext1`, USB `/mnt/usb<n>` (`ps5_platform.cpp:830-884`); title copies seen at `/mnt/{ext,usb}*/homebrew/PPSA99249` (`:190-193`). VFS layer: SMB2/3 (libsmb2), NFS (libnfs), FTP behind ordinary file calls with stall accounting (`Crux2/ps5/frontend/vfs/`, `ps5vfs_stalled_seconds`).
* Perm rule: folders 0777, files ≥0666 so FTP can read (`files-and-io.md`).
* **Write throttle**: ≈1.3 GiB burst then ≈2 MiB/s per title **[D: PROBE.md]**. Two different solutions exist:
  1. **Write broker** payload (separate ELF process; ops HELLO/OPEN/WRITE/READ/COPY… over a socket from the elfldr loader): `Crux2/ps5/broker/{protocol.hpp,server.cpp,posix.hpp,payload/}`, client `ps5_broker.cpp`; originates in OGBox (`protocol.hpp` header: "in OGBox it kept about 200 MiB/s past 2 GiB on the console" **[D]**); only `/data/`, `/mnt/usb<n>/`, `/mnt/ext<n>/` paths allowed. Used for "Fast Writes to Console Storage", the data-folder move (COPY), disc imaging.
  2. **`ps5platform/offload.h`** (write via the console FTP server on 127.0.0.1; RPCS3 installs 8× faster **[D]**): used in `Crux2/ps5/frontend/ps5_disc.cpp:22`.
  The broker is newer/more capable (it also READs and COPYs server-side); `offload.h` needs no extra process. Cemu's biggest write sources (shader caches, game installs, mlc01 saves) fit either.
* **NVMe-wear measures found** (all small, no global write budget): boot log held in RAM unless crash/asked (`Crux2/docs/dev/debugging.md` "Kept in memory", from OGBox 0.0.7); memory cards held in memory (`ps5_card_image.h`); Dynarmic perf map in memory not written per block (`LCS/ps5/patches/dynarmic/0002`: "a line per compiled block would be many small writes to the console's drive"); OGBox passes RTE no pipeline cache ("no NVMe writes"); PSFlycast flushes trace on a 250 ms timer **[D files-and-io.md]**. **Gaps**: RADV's disk shader cache in the title folder and the pipeline-warm lists are written to internal storage with no accounting; no doc quantifies bytes written per session. A wear budget would be new work for Cemu (shader caches are large).
* Crux2 `ps5_fixes_fetch.cpp`/`ps5_update.cpp`: network fetches from GitHub; `ps5_net`: sockets work on the console beyond loopback (names, SMB, HTTP via curl/OpenSSL).

## 9. Upscaling, frame generation, HDR

* **FSR4 is NOT in OGBox** [V: `grep -rIli "fsr4|fsr 4"` over OGBox finds only Mesa patch text about "VK_EXT_descriptor_heap … FSR 4.1 workloads"]. It is in **`PS5_RexGlue`**:
  * `PS5_RexGlue/thirdparty/ps5-fsr4/{ps5_fsr4.c,ps5_fsr4.h,fsr4_layout.h,fsr4_tables.h}` – BlackBearReloaded's `ps5-fsr4` at `0295398d441444d02c56fb7665b8d54441220f58`, GPL-3.0-or-later; "FSR 4.1.1 **INT8** upscaler as a native Vulkan compute runtime" (`README.txt`, `ps5_fsr4.h:4`); shaders/weights are AMD FidelityFX SDK v2.3.0 (MIT) converted by `tools/build_fsr4_runtime.py` into `fsr4_passes.h` (**46 MB, not committed; made by `ps5/tools/make-fsr4.sh`**, absent from the checkout, so the runtime cannot be built from what I have).
  * API (`ps5_fsr4.h`): `ps5fsr4_context_create(desc{physical_device,device,max_render_*,output_*,flags,pipeline_cache})`, `ps5fsr4_dispatch(ctx, desc{command_buffer,color,depth,motion_vectors,output views+layouts,render_w/h,jitter_x/y,motion_vector_scale,pre_exposure,frame_time_delta_ms,camera_near/far/fov,reset,enable_sharpening,sharpness})`, `ps5fsr4_jitter_offset` (Halton 2,3), flags `HDR`, `AUTO_EXPOSURE`, `SUBGROUP_SIZE_CONTROL` (wave64 passes), `DYNAMIC_RESOLUTION`. Records into the app's command buffer; **context may be dispatched again only after the previous dispatch completed**. Output must be `RGBA32F` storage image in `GENERAL`. Needs Vulkan 1.3 (`subgroupSizeControl` for speed).
  * Integration in RexGlue (`PS5_RexGlue/src/ui/vulkan/vulkan_presenter.cpp:2849-3180`, `ps5_fsr4_runtime.c`, `ps5_fsr4_vk.h` function table): context built **on a worker thread** (pipeline compile), `Cache/fsr4-pipelines.bin` as pipeline cache, runs as a **post-process of the final guest picture**: depth = constant 0.5 image, motion = zero image, `reset = 1` every frame (so history is *disabled* – "each picture on its own"), `camera_*`/`frame_time` constants (3150-3170) and a CPU-side `AwaitSubmissionCompletion` of the last dispatch (one in flight). That is: **as integrated today it is a spatial-only upscale with no real MVs/depth/jitter.** No console performance numbers for it appear in any file I read.
  * Implication for Cemu: Wii U games supply no motion vectors/depth/jitter either, so the RexGlue style post-process is what is available without per-game work; true temporal FSR4 would need engine-side data Cemu does not have **[I]**.
* FSR 1 (EASU/RCAS), NIS, CAS, FXAA, SMAA, SSAA: Crux2 `ps5.patch` (`GSDeviceVK_PS5.cpp`, `resources/shaders/vulkan/{fsr1.glsl,ps5_aa.glsl}`, `ps5_aa.h`), PSFlycast `ps5_fsr.cpp/ps5_aa.cpp/ps5_hdr.cpp`, PSSwanStation `fsr_spirv.inc`, `hdr_spirv.inc`. Frame generation: **MihawkGen** (`ps5_framegen*.cpp`, `ps5_mihawkgen_model.cpp`, `ps5_compute_fx.cpp` FSR3 optical flow + NIS, `ps5_framegen_pacer.h`) – the same module in Crux2, PSFlycast, PSSwanStation, PSGopher, OGBox: shared code duplicated per repo (not a library). 
* HDR10: Mesa 0020 (`wsi_videoout_set_hdr10`, needs `param.json attribute |= 0x20000000`; pixel format 10:10:10:2 BT.2020 PQ), Crux2 `ps5_hdr.h`, PSFlycast `ps5_hdr.cpp`.
* **RTE**: see §12.

## 10. Frontend / UI

| Title | UI | Settings | Game list |
|---|---|---|---|
| Crux2 | Dear ImGui "Big Picture" from PSFlycast (`ps5/frontend/bigpicture/bp_*.cpp`, `bp_pcsx2.cpp` stands in for PCSX2's `FullscreenUI`); `ps5/tests/bigpicture/preview.cpp` runs it on a PC | PCSX2 INI (`inis/PCSX2.ini` with `[PS5]` section), rows in `settings-inventory.json`/`settings-text.yaml` | library with 10 views, covers, collections (`bp_library.cpp`) |
| PSFlycast | ImGui "bigpicture" (`shell/ps5/bigpicture*.cpp/.inc`, `ps5_library.cpp`) | `ps5_frontend.h` | yes |
| PSSwanStation | `PS5_VKHomebrewUI` ("hui", BlackBearReloaded's kit, `ps5/CMakeLists.txt:25-27,310-316`) | `ps5/src/options.cpp`, per-game overrides | `library.cpp`, 3D covers |
| OGBox | Dear ImGui (`external/imgui`, `ps5/CMakeLists.txt:62-65`) + Sascha Willems base class | `ogbox_settings.cpp` | `ogbox_library.cpp` |
| PSGopher | Dear ImGui (`ps5/tools/build.sh:46`), board UI | – | board |
| PSWin/template | hui kit via `ps5/ui/*` | – | – |

Same function in two places: **Crux2/PSFlycast ImGui big-picture vs PSSwanStation/PSWin hui**. Which is newer: both active in Dec 2026; hui is the owner's stated direction for *new* titles (template, PSWin) **[I from PSWin README]**, while the PCSX2-/Flycast-derived ones keep ImGui. Cemu's own GUI is wxWidgets (`Cemu/src/gui`) and cannot be used on PS5 **[I]**; Cemu's in-game ImGui overlay (`Cemu/src/imgui`) can.

## 11. Build system, LTO/PGO, CI, release

* LTO (verified in build files):
  * Crux2: `-DLTO_PCSX2_CORE=ON` (`Crux2/ps5/tools/build.sh:134`; docs call it ThinLTO -O3 and "about 3% in the measured scene" `building.md` "Link-time optimisation" **[D]**).
  * OGBox: `PSHAKUX_LTO` default ON → `-O3 -flto=full`, whole-program at link (`OGBox/ps5/CMakeLists.txt:80-90`; deps `build-deps.sh:48,174`).
  * PSSwanStation: CMake IPO in Release (`CMakeLists.txt:55-69`). PSFlycast: no LTO flags found in its cmake/scripts [V negative]. LCS: `-O2` only (`LCS/ps5/CMakeLists.txt` `add_compile_options(-O2 …)`), no LTO/PGO. RTE: n/a.
* PGO (verified): **Crux2 only has an active PGO pipeline**: `PS5PX_PGO` = use (default when `ps5/pgo/crux2.profdata` exists – the committed 13 MB file is present, `build.sh:55-58`), `generate`, `cs-generate`; LLVM profile runtime built by `build-profile-runtime.sh` (compiler-rt matching the SDK clang) with 3 stand-ins; counters dumped on the console to `<data>/pgo/*.profraw`; `merge-profiles.sh`; staleness reporter `pgo-staleness.py` (e.g. 5.69% of counts discarded at PCSX2 `1c58e78`). **Only function counts, no measured wall-clock gain from PGO is documented**; BOLT considered and rejected (reasoning in `building.md`). PSGopher has a PGO pipeline (`PSGopher/ps5/tools/build-core.sh:52-70`, Rust `-Cprofile-use`) but **no profile is in the checkout** (`ps5/pgo` absent) → off by default. OGBox's `make-release-zip.py` mentions `ps5/pgo/*.profdata` but no such directory exists in the checkout.
* Host tests: `Crux2/ps5/tests/run-host-tests.sh` (UBSan/ASan/TSan; gcc+clang, `.github/workflows/host-tests.yml`), `OGBox/tests/run-pc-tests.sh` (`pc-tests.yml`), `PSSwanStation/.github/workflows/tests.yml`, PSFlycast `ps5-pc-tests.yml`. **No CI builds for PS5 itself anywhere** – the PS5 cross build needs the owner's sibling checkouts and a console to test.
* PC vs PS5 split: LCS: root `CMakeLists.txt` builds the PC host (`src/host/main_host.cpp`, `gfx_egl.cpp`, `audio_host.cpp`; tests `etc1-check`, `tests/clock`, `tests/recomp/difftest.cpp`) while `ps5/CMakeLists.txt` + `ps5/src/*` carry the console layer; PS5 code behind `__PROSPERO__`. Crux2 keeps a PC build of `PS5HostSys.cpp` over `mock_platform.cpp` ("host memory" test, `docs/dev/testing.md`). Both are the model for upstream-friendly separation.
* Patch carrying model (important for Cemu upstream tracking): **Crux2**: upstream at a pin + one `ps5.patch` (53,877 lines; re-exported with `fetch-pcsx2.sh --export`, `docs/dev/patches.md`); **PSFlycast**: fork with merge commits `Merge Flycast dev <rev>`; **LCS**: `ps5/patches/dynarmic/*.patch` applied by `tools/fetch-deps.sh`; **PSSwanStation**: `ps5/patches/{PS5_Mesa,PS5_Vulkan,PS5_VKHomebrewUI}/*.patch` (git-am) with `BASE` files. A 54k-line patch is hard to rebase; PSFlycast's merge-fork approach tracks upstream faster [I].
* Release workflow: one ZIP of `dist/<TITLE_ID>/` + `SHA256SUMS` only, `contentVersion` bump, CHANGELOG `Added/Changed/Fixed` bullets (parsed in-app), clean-tree `PS5PX_RELEASE=1`, notices staged by `stage-notices.py` from `ps5/notices/components.json` (`Crux2/docs/dev/releasing.md`). Owner approval required for tag/release.

## 12. Diagnostics and measurement methodology

* **Boot log** (`crux2-boot.log` / `.previous.log`, `ogbox-boot.log`, `flycast-boot.log`): line 2 = build identity digest (`build/ps5/build-identity.txt`), every start-up step, driver stderr as `radv: …`, crash report last; kept in RAM unless crash/15 s without a new picture/"Save the log" (`ps5_platform.cpp:234-348`, `ps5_logs.h`). Prefix table in `Crux2/docs/dev/debugging.md`. klog via `ps5_klog_capture_stderr` + `sceKernelDebugOutText(0, …)` (`ps5_platform.cpp:418`, `ps5_crash.cpp:96`).
* **Crash reporter**: `Crux2/ps5/frontend/ps5_crash.cpp` – own crash stack (`ps5px_install_crash_stack`), signal, fault address, registers, frame-pointer walk as offsets into the ELF, symbolised with `llvm-addr2line -e build/ps5/link/llvm-pie.elf`; `ps5/tools/run.sh` symbolises; `watchdog.txt` marker makes it report every thread's location on a hang. PSFlycast `ps5_diag.cpp`. Needs `-fno-omit-frame-pointer`.
* **Test-run file**: `test-run.txt` (`seconds N`, `game <path>`, `screenshot`, `profile`, `threaded-recording`) → `test:` lines every 5 s (fps, emu speed %, game's own rate, longest gap, gaps >40 ms, short audio writes), `slow:` lines when under 95% for 2 s, final `test: end`; driven from the PC by `ps5/tools/run.sh` using PS5_Vulkan tools (`ps5vkctl`, klog on port 3232, FTP). Sampling profiler every 2 ms with `symbols.txt` (`ps5_profiler.cpp`). PSFlycast `ps5_perf.cpp`: speed measured as **emulated clock vs console clock**, not frame count (`header`), plus `slow:`/`session:` lines.
* Performance measurement rules (PSGopher `docs/dev/performance.md`): baseline first, one change at a time, keep only if gain exceeds run-to-run spread; **"No benchmark has been run on a console yet"** (line 3) – i.e. its large plan docs (`perf/*.md`) are hypotheses, not results.
* Switches are settings read through `Host::GetBaseBoolSettingValue("PS5", …)` in Crux2, with the marker files `test-run.txt`/`watchdog.txt`/`usb-off.txt` as the exceptions.

## 13. RTE (Runtime Texture Enhancement)

* Repo `press5elect/rte`, v at 2026-12-13, C++17 + C11 API, static lib, GPL-3.0-or-later with attribution term. Headers `include/rte/{scheduler.h,vk.h,rte_vk.h,rte_c.h,config.h,cache.h,classifier.h,identity.h,scaler.h,registry.h,stats.h,reference.h,shaders.h,types.h}`; src `scheduler.cpp, vk_backend.cpp, cache.cpp, classifier.cpp, scaler.cpp, rte_c.cpp, rte_vk_c.cpp`; shaders `shaders/*.comp` precompiled to SPIR-V (1.3, Vulkan 1.1) – "nothing compiled at run time"; `src/{esr,fsrcnn}_weights.inc` embedded.
* **Borrows the app's device**: `rte::vk::Host{getInstanceProcAddr, instance, physicalDevice, device, queueFamily, retire, log, user}` / C `RteVkHost` (also `device_proc`, `pipeline_cache`, `float16`). It **never submits and never waits**: `rte::vk::BackendExecutor(*backend, cmd, hooks)` records compute into the app's command buffer outside any render pass, `scheduler.frameEnd(executor)` returns true if it bound a compute pipeline (app must rebind state); everything it frees goes through `retire` after the frame's fence. Calls: `scheduler.defined(id, content_hash_key, desc)`, `released(id)`, `touched(id, clampBits)` → image view to sample; C: `rte_vk_create/make/entry/finish_frame/gpu_stats`.
* Filters: Edge-keeping Lanczos-2 (default), Lanczos-3, FSR1 EASU, EASU+RCAS, FSRCNN, Real-ESRGAN compact, xBRZ; 2x/4x/6x; BC1-3 re-encoded on GPU; premultiplied-alpha and wrap/clamp aware; byte-budget cache; per-frame job limits; trained networks spread over frames within a **2 ms default GPU budget** learnt from timestamps (`Config::spread/spreadMs`, `rte_vk_gpu_stats`).
* Constraints: needs a compute queue family + RGBA8 storage images; Vulkan 1.1; tested on PCs only with lavapipe ("The PCs it has been tested on so far used lavapipe", README) and on the console via OGBox/Crux2; **"no PS5 adapter in RTE itself"** – grep for PS5/PROSPERO in `rte/include`, `src` finds nothing relevant [V]; the "PS5 adapter" is app-side: Crux2 `GSTextureCache_RTE.cpp` + CMake block in `ps5.patch:3862-3874` (RTE C++ interface only, because Crux2 build disables exceptions in C wrapper), OGBox `NC_HLE_RTE_*` switches (`handover.md:774-780`). OGBox claim: frame rate with RTE matched its own upscale pass "within what can be measured" (RTE README, **[D]**; docs/vulkan-backend.md lists measured GPU work 0.04-2.3 ms per image-making frame).
* Fit for Cemu: Cemu already hashes/ decodes textures to Vulkan images (`VulkanRenderer` texture cache) so the adapter would hook `defined/touched`; Wii U textures are small → good candidate **[I]**. Optional, not a core need.

## 14. LCS (Dynarmic loader)

* Architecture: guest = Android 2.4 ARMv7 (A32 JIT) or iOS 2.4.152 arm64 (A64 JIT) executable loaded by a custom ELF/Mach-O-ish loader (`src/core/elf.cpp`, `src/ios/`), HLE of libc/Android/iOS (`src/hle/`), GL ES via **Mesa Zink on RADV** (`ps5/tools/ps5gl-archive.sh`, `src/gfx/gfx_ps5gl.cpp`) or an own Vulkan 1.4 renderer (`src/gfx/vk/`, `cmake/vkr.cmake`); RTE on the Zink path (`src/gfx/rte_zink.cpp`).
* Dynarmic: `azahar-emu/dynarmic` pinned `a46601580d55…` (`tools/fetch-deps.sh`), `DYNARMIC_FRONTENDS "A32;A64"`, bundled externals, `target_link_libraries(lcs_core PUBLIC dynarmic)` (`CMakeLists.txt:18-23,58`). Two PS5 patches: `0001` (code cache in `ps5_exec_allocate`, `useProtect=false`; commit message: flexible pool 403 MiB too small for 128 MiB/core caches) and `0002` (perf map in memory, `dynarmic_perf_map_enable/each`).
* iOS arm64 path additionally has a static recompiler (`src/ios/recomp/runtime.cpp`, `tools/recomp64`) with explicit MXCSR switch (`kMxcsrIeee 0x1F80`, `HostFp` RAII, lines 31-46).
* Tests: `tests/clock` (`run-clock-tests.sh`), `tests/recomp/difftest.cpp`, `etc1-check`. No CI workflow. Release: v1.0.0 2026-12-17.

## 15. PSGopher: applicability
Little for Cemu. It runs Gopher64's **interpreters** (no JIT; docs rule: "nothing here involves a JIT", `docs/dev/perf/ps5-platform-optimisation.md:3`) and parallel-rdp on RADV, in Rust (`ps5/rust/x86_64-sie-ps5.json` custom target). Useful pieces: a Vulkan-compute-only renderer proving compute-heavy RADV paths, the benchmark-mode file protocol (`/data/psgopher/benchmark.txt`, `performance.md:21-70`), and copies of elevation/broker. Its own perf docs state no console benchmark had been run (`performance.md:3`).

## 16. PS5_RexGlue (not in the requested list; worth reading)
Xbox 360 recompilation runtime (Xenia-derived) with a full **GPU command processor → Vulkan** (`src/graphics/vulkan/{command_processor,pipeline_cache,render_target_cache,shared_memory,texture_cache,primitive_processor}.cpp`) running on PS5 RADV, 6 recomp titles in `PS5-Xbox360-Recomps` (PS5 versions 0.1.x, branch `main-ps5`, `PINS`). Only 2 `__PROSPERO__` sites (`src/core/mapped_memory_posix.cpp`, `filesystem_posix.cpp`) – the rest uses the standard platform layer. Its last commit is 2026-11-06 (older than the Dec titles; pinned `vulkan_rev f410e67`, mesa `1ba9874`, so **older driver pins** than PSSwanStation/PSFlycast). It is the best precedent that a Latte-like guest-GPU renderer (RT cache, shared memory, pipeline cache) works under PS5 RADV, but I have no hardware results from it.

## 17. Same problem, solved differently – which is better/newer

| Problem | Variants | Judgement |
|---|---|---|
| Exec memory API | `ps5_exec_alloc(&req{FIXED})` in a pre-reserved range (Crux2) vs `ps5_exec_allocate(size, near)` (PSFlycast, LCS) | Both exist in the fork; the second is simpler and does the ±2 GiB placement for you; Crux2's needs the reserved range because PCSX2 wants code adjacent to its `Main` arena. **Needs the platform repo to confirm both are current.** |
| Driver patch series | Crux2 0001-0024 on Mesa main 2026-10-31 (HOLD) / OGBox 0001-0026 (Mesa main to 2026-11-28) / PSSwanStation+PSFlycast 0001-0020 on PS5_Mesa main 2026-11-17 (+OGBox 0025) | **OGBox/PSSwanStation/PSFlycast are newer**; Crux2 is the only one still held (its HOLD note is superseded by OGBox's fix). Use PSSwanStation's series (clean `git am`, `BASE`) as starting point. |
| Write throttle | broker payload vs `offload.h` | broker: more capable, process dependency; offload: platform-level. |
| Pipeline warm-up | Crux2 binary selector lists + fast-then-optimise vs PSFlycast text lists | Crux2 newer/richer. |
| Thread layout | Crux2 `PS5ThreadLayout` (copied into PSFlycast, LCS) vs OGBox (guest CPU on cpus 0-1) | Crux2's is the source. |
| UI | ImGui bigpicture vs hui | see §10. |
| MXCSR | CRT-level `ps5_fp_ieee` + inherit (PSFlycast) vs per-thread (LCS) vs none visible (Crux2) | PSFlycast's pthread wrapper is the most robust. |
| Pad decode | `src/platform.c` template (buttons only) vs `ps5_input_source.cpp` (motion/touch) | latter. |

## 18. Reuse matrix

| Subsystem | Best existing reference | Reusable implementation (files / functions) | Required adaptation for Cemu |
|---|---|---|---|
| **PS5 platform** | **Crux2** (full title skeleton) + template layer (PSWin `ps5/src/{main.cpp,platform.c,platform_host.c}`) | `ps5/src/platform.c` (`platform_init`, `catchReturnFromMain`); `ps5/elevation/*` + `build-elevator.sh`; `ps5/tools/{setup-sdk.sh,bootstrap.sh,link-title.sh,build.sh,check-sources.sh}`; `ps5/sce_sys/param.json`; `PS5SystemModules::FindFunction` (`ps5_keyboard.cpp:132`); thread layout/priority (`ps5_thread_layout.*`, `ps5_priority.*`); PSFlycast `ps5_threads.cpp` + `runtime/ps5_crt.cpp` | New title id + `param.json`; replace Cemu's `main()`/wx startup with a PS5 launcher (no wx); route exit via `sceSystemServiceLoadExec("exit")`; set IEEE MXCSR at CRT + every thread; pin ≥ same SDK revision (take newest `PS5_PayloadSDK` pin among projects; **verify `611893f` vs `88d6e41`**); decide thread map for Cemu's PPC cores/GPU thread/audio (Cemu runs 3 Espresso cores + GPU thread + shader compile threads) |
| **Vulkan / RADV** | **PSSwanStation/PSFlycast** for the driver series; **Crux2** for renderer integration | Driver: `PSSwanStation/ps5/patches/PS5_Mesa/0001-0020` + `BASE`, `PSFlycast/shell/ps5/build-radv-psflycast.sh`; loader: Crux2 `ps5.patch` `VKLoader.cpp` hunk; display: `VKSwapChain::CreateDisplaySurface` (Crux2) / `ps5display::` (PSFlycast `vulkan_context.cpp:207-335`); env setup `ps5_host.cpp:2498-2595`; `PS5_RexGlue` Vulkan GPU-emulator patterns | Replace Cemu's `VulkanAPI` loader and surface creation (Cemu uses window-system surfaces) with ICD + `VK_KHR_display`; probe extension set Cemu requires (transform feedback, custom border colour, robustness2, depth clip, etc.) against the console's `CTS_GAPS.md`; decide `RADV_THREADED_RECORDING`; adopt pipeline warm-up + fast-then-optimise; single graphics ring (no async compute) |
| **CPU / JIT** | **Crux2** (`PS5HostSys.cpp`) and **PSFlycast** `core/linux/posix_vmem.cpp`; **LCS** for the 4 GiB guest window and Dynarmic cache | `PS5HostSys.cpp` (`ReserveNear`, `SharedMemoryMappingArea::{Create,Map,Unmap}`, `PageFaultHandler::{SignalHandler,Install}`); `LCS/src/core/memory.cpp:133-165` (`ps5_vrange_reserve` 4 GiB + `ps5_vrange_commit`); `LCS/ps5/patches/dynarmic/0001`; `ps5platform/context.h` | Implement Cemu `MemMapper` (`ReserveMemory/AllocateMemory/FreeMemory`) over `ps5_vrange_*`/`ps5_shm_*`/`ps5_exec_*`; keep 16 KiB-page-safe code-invalidation (Cemu's recompiler invalidation granularity vs 16 KiB) – see PCSX2 vtlb fixes; keep JIT code within ±2 GiB of the executable if Cemu emits rel32 calls to host helpers (Cemu's x64 backend: verify); PPC fault handler uses `mc_rip`/`mc_err`; FTZ/DAZ; not a `.text` exec problem (JIT blocks only); **no existing Cemu-equivalent dual-mapped/W^X path needed** |
| **GPU resources** | **Crux2** (Mesa 0007/0021/0023/0024, `PS5SharedTargetMemory`, `PS5LogMemory`) | The Mesa patches; `GSDeviceVK_PS5.cpp` memory logging; OGBox 0018 | Keep Cemu's Vulkan memory allocation strategy compatible with the driver's direct-memory (≈12 GiB shared with 4 GiB guest + JIT + heap); budget guest 4 GiB + caches + VRAM carefully; Cemu's large texture/buffer caches need `VK_EXT_memory_budget` handling; choose one of OGBox 0018 / Crux2 0023 (do not combine) |
| **Input** | **Crux2** `ps5_input_source.cpp` (+ `ps5_aim_logic.h`) | PadSample struct (`:89-115`), pad open/retry/read/vibration/lightbar, motion/trigger NID lookups (`:372-405`), SDL-name presentation, touch decode | Implement Cemu `ControllerProvider` for PS5 (Cemu has SDL/XInput/DSU/Wiimote providers) mapping DualSense → Wii U GamePad/Pro/Classic; gyro→GamePad motion (rates/units), touchpad→GamePad touchscreen (nothing exists – new); rumble via `scePadSetVibration` |
| **Audio** | **Crux2** `ps5_audio_stream.cpp` | `AudioOut` open/worker pattern, grain/fallback logic | New Cemu `AudioAPI` backend; Cemu audio is 48 kHz + 6-ch + GamePad speaker/TV – pick 8-ch path (unverified on hardware) |
| **Filesystem** | **Crux2** (`ps5_platform.cpp`, vfs, broker) | `ps5_platform.cpp:707-884` (data dir/storage discovery), `ps5/frontend/vfs/*` (SMB/NFS/FTP), `ps5/broker/*` + `ps5_broker.cpp`, `ps5platform/offload.h` use in `ps5_disc.cpp`, 0777/0666 chmod policy | Map Cemu's `mlc01`, `shaderCache`, `title` dirs to `/data/<id>` and `/mnt/*`; USB reach via elevation; route large writes (shader caches, installs) through broker/offload; **define a wear budget** (nothing exists) |
| **Build system** | **Crux2** (scripts) + **PSSwanStation/LCS** (CMake toolchain, `fetch-deps`) | `ps5/tools/*`, `PSSwanStation/ps5/toolchain.cmake`, `LCS/tools/fetch-deps.sh`, PGO scripts, `stage-notices.py`, `make-release-zip.py` | Cemu is CMake + vcpkg-style deps (boost, fmt, zarchive, glslang, wx…) – every dep must be cross-built static; drop wx/SDL-window/GTK; add `__PROSPERO__` guards; PGO per Crux2 optional later; release as one ZIP + SHA256SUMS |
| **Diagnostics** | **Crux2** (`ps5_platform.cpp` log, `ps5_crash.cpp`, `test-run.txt`, profiler) | boot-log in memory/always modes, build identity line, crash report, `run.sh` test harness, PSFlycast `ps5_perf.cpp` speed metric | Replace Cemu's `cemuLog` sink; add `test-run`-style harness (game path, N seconds, screenshot); emulated-time-based speed metric |
| **Frontend** | **Crux2/PSFlycast** ImGui bigpicture; alt **PSSwanStation** hui | `bp_library.cpp`, `bp_settings*.cpp`, `bp_quick.cpp` (+ `ps5/tests/bigpicture` PC preview) | New Cemu launcher/library for Wii U titles (RPX/WUD/WUX/WUA), settings model mapping `config` XML to rows; no wx |
| **Upscaling** | **Crux2** compute FX + RTE; **PS5_RexGlue** for FSR4 | `ps5_compute_fx.cpp`, FSR1/CAS/NIS passes, `ps5_aa.glsl`, `ps5_hdr.h`; `thirdparty/ps5-fsr4/*` + `vulkan_presenter.cpp:2849-3180`; RTE `include/rte/*` | Hook final-image passes in Cemu's `VulkanRenderer` presenter; FSR4 only as RexGlue-style spatial post-process (flat depth/zero MV, `reset=1`) unless real MVs exist; 46 MB generated pass tables must be rebuilt (`make-fsr4.sh`, not in checkout); GPU cost on PS5 not documented anywhere I read |

## 19. Surprises / things to double-check
1. **FSR4 lives in PS5_RexGlue, not OGBox**, as a vendored third-party INT8 runtime used with dummy depth/MVs (§9).
2. **Crux2's Mesa HOLD is stale**; OGBox 0025 contains the fix for the GPU hang that caused it (§3.1).
3. **Threaded recording** is off by default in the driver but on by default in Crux2's settings (§3.1) – the skill doc and the code disagree on the effective default.
4. **No async compute** – everything is one graphics ring (OGBox handover).
5. **Two exec-memory API shapes** in use (§4); platform repo needed to settle.
6. Console **page size 16 KiB** impacts Cemu's page-based code-invalidation and any 4 KiB assumptions.
7. **PS5 CI does not exist**; all "verified" statements are owner's console runs; READMEs themselves warn many recent features are untested on hardware (`Crux2/README.md`, `PSSwanStation/README.md`).
8. `PS5_VulkanTemplate`: not available; PSWin shows it at `b577e950` (README) – **newest template could not be checked**.
9. Crux2's `ps5.patch` is 53,877 lines on one upstream pin – a maintenance model that will not suit Cemu's fast upstream; PSFlycast's merge model is closer to the owner's "track upstream" rule.
