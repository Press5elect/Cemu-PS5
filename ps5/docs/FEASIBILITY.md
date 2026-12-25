# Cemu-PS5: technical feasibility report

Date: 2026-12-20. Milestone M0 (audit and feasibility). Nothing has been built or run on a console yet.

Inputs: research reports `research/01`–`05` in this folder, spot-checked against the source trees listed in
`HISTORY.md`. Where a report and the source disagreed, the source wins and the correction is noted.

Labels: **VERIFIED** (read in source, a commit, or the owner's own record, with a citation; or tested here),
**INFERRED** (reasoned from verified facts), **RECOMMENDATION**, **UNKNOWN-needs-console**.
Third-party performance figures are quoted as *their claims*. No numbers in this document were measured by me.

Path conventions: Cemu paths are relative to `src/` at upstream `2a7f632d`. Owner repositories are named by
their folder (`Crux2/…`, `PSFlycast/…`). The skill documents are cited as `ps5-homebrew/platform-layer.md`
and so on.

---

## 1. Executive verdict

**Feasible, with no redesign of Cemu's emulation core.** A native PS5 title built from current upstream Cemu
`main`, on the owner's stack (PS5_PayloadSDK `ps5platform`, PS5_Vulkan's RADV link recipe, the PS5_Mesa
series), is achievable. The work is platform plumbing at seams upstream already has. All of it is
*Not implemented* today.

What makes it feasible (all VERIFIED):

- Upstream isolated wxWidgets behind one header, `gui/interface/WindowSystem.h` (`67de63be`, #1633). It made
  SDL optional (`8e3e961b`, #1895) and made FreeBSD a build target (`4efa40c5`, #1632). The PS5 compiler
  predefines `__FreeBSD__ 9`, `__PROSPERO__ 1` and `__SCE__ 1` (re-tested here with clang 18.1.3).
- Cemu's Vulkan renderer needs only loader, surface and extension-list changes. Every optional extension it
  uses has a coded fallback (`04` §A1, `Vk/VulkanRenderer.cpp:46-68,1338-1379`).
- The PPC recompiler needs no IML or register-allocator change. Generated code never patches itself and
  reaches all host targets through `mov reg, imm64`, so it has no rel32 or W^X constraint (`05` §2).

What blocks a naive build (each has a known fix):

| # | Blocker | Evidence | Fix (owner, see §2–§3) |
|---|---|---|---|
| B1 | `__attribute__((ms_abi))` is rejected by `x86_64-sie-ps5` | `Common/precompiled.h:582-586`; re-tested: "'ms_abi' calling convention is not supported for this target" | Make `ATTR_MS_ABI` empty on PS5. Route host calls from generated code through MS→SysV thunks. |
| B2 | JIT code from `mmap(PROT_EXEC)` is refused | `ps5-porting/memory-and-jit.md` "JIT code"; `BackendX64.cpp:1345-1364` | `ps5_exec_allocate` (`ps5platform/exec.h`) |
| B3 | Guest 4 GiB space and 512 MiB jump table come from plain `mmap` (flexible pool, unplaced) | `HW/MMU/MMU.cpp:129-146`, `PPCRecompiler.cpp:687`; `platform-layer.md` "Two pools" | New `MemMapperPS5` on direct memory, placed outside the GPU window |
| B4 | `ucontext` fibers overrun the SDK's `ucontext_t` | `util/Fiber/FiberUnix.cpp`; `PS5_RexGlue/include/rex/thread/fiber.h:61-71` | Assembly fiber switch |
| B5 | No frontend except wx; X11/GTK3 are `REQUIRED` on non-Apple Unix | root `CMakeLists.txt` `find_package(X11 REQUIRED)`; `Common/platform.h:8-17` | PS5 `WindowSystem` + an ImGui frontend; guarded CMake |
| B6 | Vulkan through `dlopen("libvulkan.so")` plus a window-system surface | `Vk/VulkanAPI.cpp:146-212`, `Vk/VulkanRenderer.cpp:1683-1698` | `vk_icdGetInstanceProcAddr` plus a `VK_KHR_display` plane surface |

Main residual risks are runtime-only and **UNKNOWN-needs-console**. They are listed in `RISKS.md`:

- the cold-shader-cache GPU hang history of the PS5 Mesa series;
- direct-memory placement of about 4.6 GiB of reservations next to RADV's GPU window;
- extension availability on the console;
- whether the emulated CPU, not the GPU, limits speed.

---

## 2. CPU / JIT feasibility

### 2.1 Findings (VERIFIED unless marked)

| Component | Status on PS5 | Evidence |
|---|---|---|
| Interpreter, IML front end, optimiser, register allocator, x64 emitter | Portable C++. No change needed. | `05` §2 rows 1–5 |
| Host-call ABI | Does not compile | B1. Surface: `PPCRecompiler_virtualHLE` (`BackendX64.cpp:156`), `fres_espresso`/`frsqrte_espresso` (`PPCInterpreterInternal.h:194-195`), `PPCRecompiler_GetTBL/TBU` (`PPCRecompilerImlGen.cpp:449-454`), and the generated enter trampoline (`BackendX64.cpp:1609-1657`). 21 `ATTR_MS_ABI` uses in `src/` (grep). |
| rel32 reach | No constraint | All external targets go through `mov rax, imm64` (`BackendX64.cpp:288,293-295,537,1630-1632,1671`). Crux2's `ReserveNear` is not needed. |
| Code cache | RWX 4 MiB `mmap` chunks, never freed | `BackendX64.cpp:1345-1364`; `PPCRecompiler.cpp:592` "todo - free x86 code" |
| W^X / dual mapping | Not needed | Code is written once before it is published (`BackendX64.cpp:1600`). `exec.h` regions are RWX (`memory-and-jit.md`). |
| Fastmem / SIGSEGV | Not used | Guest access is `[R13 + reg + imm]`. `ExceptionHandler_posix.cpp` only reports crashes. |
| 16 KiB host pages | Already supported upstream | `00ff5549` (Apple Silicon). Guest pages are 128 KiB (`05` §3.6). |
| Zen 2 ISA | Everything used is present: MOVBE, LZCNT, BMI2, AVX; PEXT is correctly off on family 0x17 | `Common/cpu_features.cpp`; `05` §2 |
| Timers | RDTSC calibration takes about 3 s at boot. `clock_gettime` is about 20 µs on the console. | `PPCTimer.cpp:34-82`; `Crux2/ps5/frontend/ps5_clock.h:6-10` |
| TLS | Emulated (`-femulated-tls`): a call per access | `toolchain.md` |

**Verdict: feasible.** Report `05` estimates about 300–500 changed lines in about 8 upstream files plus new
files (INFERRED, not a measurement).

### 2.2 RECOMMENDATION: on-demand thunks instead of a wrapper macro

A macro around each host-call target in the IML-generation files would work, but a host call that upstream adds
later without the macro would compile and then crash at run time.

On PS5 *every* `call_imm`/`MACRO_HLE` target is a SysV function, because `ATTR_MS_ABI` is empty. So the
complete fix is to emit through a thunk at the two emitter sites in `BackendX64.cpp`
(`PPCRecompilerX64Gen_imlInstruction_call_imm`, the `MACRO_HLE` case). The thunk is looked up in, or
generated into, a small pointer→thunk cache in exec memory. This covers new upstream call sites by
construction and touches only `precompiled.h` and `BackendX64.cpp`. A thunk saves what
the Microsoft convention keeps and SysV does not (RDI, RSI, XMM6-15), aligns RSP and moves the arguments.

### 2.3 MXCSR — decision

Report 05: upstream sets FTZ only, and the console's DAZ must be cleared.

| Fact | Evidence |
|---|---|
| A PS5 title starts with MXCSR `0x9fe0` = FTZ + DAZ + all exceptions masked. Desktop OSes start at `0x1f80`. | `ps5-homebrew/platform-contracts.md:109`; `memory-and-jit.md` "Threads" |
| Upstream sets only FTZ on guest-core threads: `_mm_setcsr(_mm_getcsr() \| 0x8000)`, so on PC a core thread runs `0x9f80` (FTZ=1, DAZ=0) | `Cafe/OS/libs/coreinit/coreinit_Thread.cpp:27-31`, called at `:1314` (fiber entry) and `:1361` (core thread) |
| Upstream manages rounding bits only on Windows | `PPCRecompiler.cpp:120-125` |
| The owner's titles set IEEE at CRT start and inherit MXCSR into child threads | `PSFlycast/shell/ps5/runtime/ps5_crt.cpp:93` (`ps5_fp_ieee()`), `PSFlycast/shell/ps5/ps5_threads.cpp` (`ldmxcsr` in the trampoline); LCS per guest thread (`LCS/src/hle/pthread.cpp:234`) |

**Decision (accuracy first): reproduce PC Cemu's floating-point state exactly.**

1. At CRT start, call `ps5_fp_ieee()`. Use the MXCSR-inheriting `pthread_create` wrap (PSFlycast
   `ps5_threads.cpp`) so every host thread starts IEEE (`0x1f80`), as on PC.
2. In `ConfigureHostFloatingPointEnvironment`, under `__PROSPERO__`, set
   `(_mm_getcsr() & ~0x0040u) | 0x8000u`. That is FTZ on, DAZ off, rounding preserved, the same as PC.
   This makes step 2 independent of step 1.
3. The fiber switch saves and restores MXCSR per fiber, so guest threads keep this
   state across switches.
4. Build with `-fdenormal-fp-math=ieee` (mandatory flag, `toolchain.md`).
5. The boot log records MXCSR on each core thread, the GPU thread and the audio thread.
6. A/B on hardware: add a front-end test setting, *CPU › Denormals-are-zero (test only, inaccurate)*,
   default **off**. Run the denormal-sensitive titles (TESTING.md §5.5) with it on and off, and compare
   against PC Cemu captures. Until that A/B is run, the policy rests on parity with PC Cemu, the reference
   implementation (INFERRED), not on observed differences.

### 2.4 Executable memory — decision

Tension: Crux2 `ps5_exec_alloc` vs PSFlycast/LCS `ps5_exec_allocate(size, near)` vs the kernel's
`sceKernelJitCreateSharedMemory`.

- **VERIFIED:** both owner APIs are in the same SDK. Crux2 itself uses `ps5_exec_allocate(bytes, 0)` in
  `Crux2/ps5/frontend/ps5_native_loader.cpp:35`. It uses `ps5_exec_alloc(&request{PS5_EXEC_FIXED})` only
  where PCSX2 needs code at a fixed address in a reserved range (`Crux2/ps5/common/PS5HostSys.cpp:242-256`).
- `sceKernelJitCreateSharedMemory`/`sceKernelJitMapSharedMemory` need rights a title gets only from a HEN, so they
  are **HEN/firmware-specific**.
- **Decision:** use `ps5_exec_allocate(size, hint)` / `ps5_exec_release`, the owner's platform layer, served
  inside `MemMapperPS5` for `P_RWX` requests. `BackendX64.cpp`'s allocator stays unchanged. Cemu needs no
  placement (§2.1), so `ps5_exec_alloc`/`PS5_EXEC_FIXED` is not needed. Do **not** use `sceKernelJit*`.
- The boot log reports cumulative exec bytes. The cache is never freed upstream, so measure its growth before
  choosing a cap (RISKS R07). If no exec memory is available, fall back to the interpreter with a visible
  message.

### 2.5 Guest memory, jump table, fibers, timers

- `MemMapperPS5.cpp` (new) handles the main memory operations:
  - `ReserveMemory` → `ps5_vrange_reserve`, outside the GPU window `0x2_0000_0000–0x3_0000_0000`
    (`Crux2/ps5/common/PS5HostSys.cpp:41-45`). `[0x40_0000_0000,0x80_0000_0000)` is kept
    free too.
  - `AllocateMemory(fromReservation)` → a direct-memory commit at the address. LCS uses `ps5_vrange_commit`
    (`LCS/src/core/memory.cpp:60-70,133-140`); Crux2 uses `ps5_shm_create`/`ps5_shm_map(PS5_SHM_FIXED)`.
    Rounding to the 64 KiB direct unit: `05` §2.
  - `FreeMemory` → `ps5_shm_unmap(…, PS5_SHM_KEEP_RESERVED)` with real decommit, so that title stop frees
    RAM (ROADMAP M10).
  - `GetPageSize` → 16384.
  - It is written on `ps5platform` helpers. Raw `sceKernel*` calls are kept only if a helper is missing, and are
    marked firmware-specific.
- **Fibers:** my own `FiberPS5.cpp` (asm switch saving the SysV callee-saved registers, MXCSR and
  the x87 control word, no syscall; 2 MiB stacks with a guard page; `SA_ONSTACK`). The `Fiber` interface stays
  unchanged.
- **Clock:** adopt Crux2's whole-title `clock_gettime` wrap (`Crux2/ps5/frontend/ps5_clock.{h,c}`). It runs
  on the TSC from `sceKernelGetTscFrequency`, re-checked against the kernel clock once a second and slewed at
  most 1 ms/s. An unchecked TSC rate can make a title run slow, which is the reason for
  the check.
  - Under `__PROSPERO__`, `PPCTimer` takes `sceKernelGetTscFrequency` and skips the 3 s calibration.
  - `HighResolutionTimer` does not trust `clock_getres`: the console's `clock_getres` reports 81 ns, and timers ran
    81× fast.

### 2.6 Interpreter-first

The interpreter needs B3/B4 and the clocks but not B1's thunks or B2. RECOMMENDATION: the first guest code
runs in the interpreter (ROADMAP M4a), so a guest-memory or fiber fault is never confused with a JIT fault.
The JIT follows in M4b. The recompiler is upstream's default CPU mode, and a title boot on the interpreter
only proves correctness, not speed.

---

## 3. Vulkan / RADV integration

### 3.1 Findings

- **Loader (VERIFIED):** `VKFUNC*` macro table (`Vk/VulkanAPI.h:18-46`), `VK_NO_PROTOTYPES`. One
  `__PROSPERO__` branch in `VulkanAPI.cpp` resolves the global commands from `vk_icdGetInstanceProcAddr(NULL,
  …)`, and resolves `vkGetDeviceProcAddr`/`vkEnumerateDeviceExtensionProperties` from the instance. Pattern:
  Crux2 `ps5/patches/pcsx2/ps5.patch:20833-20881`. ImGui shares the table
  (`imgui/imgui_impl_vulkan.h:26`).
- **Surface (VERIFIED pattern, INFERRED for Cemu):**
  - `Backend::PS5Display` in `WindowSystem.h`;
  - `VK_KHR_display` in the instance list;
  - a plane-surface branch in `CreateFramebufferSurface` (`Vk/VulkanRenderer.cpp:1683`).
  - The PS5 `WindowSystem::GetWindowPhysSize` must return the mode's visible region, or
    `UpdateSwapchainProperties` (`:3031-3065`) recreates the swapchain in a loop.
- **Display (VERIFIED, owner record):**
  - one display, one plane;
  - modes 3840×2160 / 2560×1440 / 1920×1080 at 59.94 Hz, plus 119.88 Hz when `param.json attribute3`
    requests it;
  - FIFO only (`04` §B3).
  - Cemu falls back to FIFO by itself.
  - Present mode 3 (`VsyncDriver`) asserts outside Windows (`Vk/VsyncDriver.cpp:203-207`) and must be hidden.
- **Required features (EXPECTED, UNKNOWN-needs-console):**
  - `VK_KHR_swapchain` and `VK_KHR_sampler_mirror_clamp_to_edge`;
  - forced core features: `independentBlend`, `samplerAnisotropy`, `imageCubeArray`, `occlusionQueryPrecise`,
    `depthClamp`, `depthBiasClamp` (`Vk/VulkanRenderer.cpp:677-709`);
  - BC1–5 textures, which have no fallback.
  - `VK_EXT_pipeline_creation_cache_control` is what enables async pipeline compilation. Without it, every
    missing pipeline compiles synchronously.
  - **The M3 capability dump retires all of these.**
- **Not needed (VERIFIED by grep):** `VK_EXT_transform_feedback`. Streamout uses vertex-stage storage
  writes, so it needs `vertexPipelineStoresAndAtomics`.
  - Correction to report 01, which called transform feedback "Cemu's geometry/stream-out path": it is
    not used.
- **Threads (VERIFIED):**
  - shader compile ×2;
  - pipeline compile `2+(cores−3)`, at most 8;
  - stable-cache compile `clamp(cores,1,8)`.
  - `hardware_concurrency` likely reports 16 while the title may use 13 CPUs (`04` §A3). Cap these in
    `util/helpers/helpers.cpp`.
- **Sync points (VERIFIED):**
  - the previous frame's fence at present;
  - `GX2DrawDone` forcing readbacks and queries to finish (`OS/libs/gx2/GX2_Event.cpp:218-235`);
  - synchronous compile of "essential" draws (`Vk/VulkanRendererCore.cpp:199-283`);
  - `vkDeviceWaitIdle` on swapchain recreation and ImGui buffer growth.
  - These stay as upstream has them: they are accuracy-preserving.
- **Single graphics ring, no async compute** (`ps5-homebrew/vulkan-on-radv.md:20`;
  `OGBox/docs/dev/handover.md:466-477`). Cemu does not use async compute.

### 3.2 Mesa base — decision

| Candidate | State | Evidence |
|---|---|---|
| Crux2 `ps5/patches/mesa-27` (HOLD at Mesa main `0618bfe0ffb`, 2026-10-31) | **Stale.** The HOLD records that the 2026-11-15 refresh hung the GPU on cold-cache first starts. OGBox 0025 carries the ACO null-SGPR/`has_gfx101_hazards` fix. | `Crux2/ps5/patches/mesa-27/HOLD`; `OGBox/ps5/patches/mesa-27/README.md` (0025) |
| OGBox `0001-0026` (Mesa main to `05eb1dc97c0` + fixes to `afec8ff3038`, 2026-11-28) | Newest Mesa-main content, but a per-title series | OGBox README |
| PSSwanStation `ps5/patches/PS5_Mesa/0001-0020` on PS5_Mesa `75238ae4db32` (result `c9a92597421d`), byte-copied in PSFlycast with `EXPECTED_TREE cb09c334` | **Newest consolidated series.** It includes Crux2 0001-0004/0010-0017/0021-0024, OGBox HDR10, OGBox 0025/0026. | `PSSwanStation/ps5/patches/README.md`; `PSFlycast/shell/ps5/build-radv-psflycast.sh:11-66` |
| PS5_Mesa `main` | `25771336` (2026-12-18): two commits on top of `75238ae`, "fix GC 10.1.3 NGG/compute-GS faults and guard pipeline upload OOM" and "use VRAM gs_compute_heap for direct GS scratch and fix passthrough GS detection". **Geometry-shader fixes: directly relevant to Cemu.** | `git fetch` of `mihawk-99/PS5_Mesa` main, 2026-12-20 |

**Decision (policy: newest Mesa main with the PS5 series on top):**

- **M3 base:** PS5_Mesa `main` `25771336` plus the PSSwanStation/PSFlycast series 0001-0020, re-applied with
  `git am`. Record the result tree like PSFlycast's `EXPECTED_TREE`. Applying it cleanly on `25771336` is
  INFERRED (the series' base is its grandparent) and is the first M3 task.
- **Follow-up refresh:** merge current upstream Mesa `main` onto that (OGBox 0025's method). The newest Mesa
  main revision could not be read from this sandbox (UNKNOWN).
- **Gate for every new driver merge:** the first console test is a cold-shader-cache start (RADV cache folder
  and Cemu's caches empty) of the GS-heavy and pipeline-heavy test titles. A hang there reverts the pin. That
  is the HOLD's failure mode.
- **Driver work to try in M9**, each measured:
  - submissions made by a thread of their own, if `sceAgcDriverSubmitDcb` holds the GPU thread for long;
  - non-temporal writes to the ring.
  - Crux2's title-wide clock wrap also covers the driver's own clock reads (`ps5_clock.h` header).
- Where these land: a fix that the next title would also need belongs in PS5_Mesa (`ps5-homebrew/stack.md`,
  "Which project gets the change"). Until it lands there, carry it in `ps5/patches/mesa/` with `BASE` and
  `EXPECTED_TREE`, as PSFlycast does.

### 3.3 Owner practices to apply (VERIFIED in owner repos)

- `MESA_SHADER_CACHE_DIR` must be set, with the effective group id equal to the real one, or RADV's disk cache
  turns itself off (`Crux2/ps5/frontend/ps5_platform.cpp:617-639`).
- Link the release RADV archive. The debug archive compiles 5–6× slower (`vulkan-on-radv.md:101-104`).
- Swapchain of 5 images with queue depth control (`wsi_videoout_set_queue_depth`, Crux2 VKSwapChain hunk).
  This is an M9 experiment; upstream's `max(2,minImageCount)` is the default until measured.
- `RADV_THREADED_RECORDING`: driver default off, "not yet measured faster" (`vulkan-on-radv.md:114-119`).
  Crux2 defaults it on (`Crux2/ps5/frontend/ps5_host.cpp:2498-2506`). Default **off** here, with an M9 A/B.
- Pipeline warm-up: Cemu already has it (`<tid>_vkpipeline.bin` plus its loading screen). Crux2's "fast
  pipeline then optimise" (`VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT`) is an M9 experiment. Its source is
  marked "Needs proper testing".
- **Never rely on a warm cache** (`ps5-porting/SKILL.md` "Rules for emulators"). Async compile is upstream's
  default (`config/CemuConfig.h:448`). It needs `pipeline_creation_cache_control` (above).

**Verdict: feasible.** About six upstream files change (§4.2 lists them). The risk is runtime-only.

---

## 4. Upstream and fork comparison

### 4.1 Candidates

| Base | Upstream sync | What it is | Use |
|---|---|---|---|
| **Upstream `cemu-project/Cemu` main `2a7f632d`** (2026-12-17, `v2.6-438`) | — | Has the three seams (#1633, #1895, #1632), recent recompiler fixes (`540487bf`, `8303fede`, `922f6179`), and title-state reset work (RISKS R14) | **Starting point** |
| Cemu-nx (`nx/main` `b8c55be8`) | 0 behind / 147 ahead | Switch port. Headless init, GamePad composite layouts, guest-memory import. GPL-3.0 third_party (LSFG, Mako). | Reference by pattern only |
| cemu-libretro (`libretro/libretro` `fb16de3f`) | 27 behind | wx/SDL/cubeb deleted; layout math; lifetime fixes | Port 2 commits + layout math |
| SSimco `android` (`7c2324ed`) | 175 behind, stale since 2026-07-02 | Small, upstream-style commits | Cherry-pick a few, as needed |
| CemuExtend, Cemu-GP, Meltedvulture | — | Mod platform / Linux GamePad bridge / mirror | Nothing |

**Decision:** fork upstream `main` with full history, in `Press5elect/Cemu-PS5`, and merge upstream
regularly (§ARCHITECTURE 1).

### 4.2 Exact list of changes to port (with attribution)

Abbreviations: **P** = port the code, adapted (keep the original licence and add credit). **R** =
re-implement from the pattern (credit as inspiration). **—** = do not take.

| # | Source | Item | Files | Action | Milestone |
|---|---|---|---|---|---|
| — | My own | `CEMU_PS5` CMake option, X11/GTK guards, `ATTR_MS_ABI` empty, the display; thunks, fibers, the memory mapper; audio, pads; never an empty keys.txt; `Code`/`Content`/`Meta` in any case; sockets without SIGPIPE; copies and readbacks kept inside their images; descriptor pools as they are needed | `src/platform/ps5`, PS5 hunks in Cemu's files | written for this port | M1–M7 |
| 19 | libretro `f6388d6e` | free guest memory, recompiler reservation and code on title stop | `MMU.cpp/.h`, `PPCRecompiler.cpp`, `BackendX64.cpp/.h`, MemMapper | P (MPL-2.0, credit WizzardSK/cemu-libretro contributor "Chris") | M10 (in-process relaunch) |
| 20 | libretro `ee143fcc` | wait for PPC timer measurement before unload | frontend | R | M10 |
| 21 | libretro `LibretroDRC.h` (`LibretroDRC_ComputeViewport`) + Cemu-nx `SwitchGamePadLayout` | layout maths | new | R (credit both) | M8 |
| 22 | SSimco `03e1aab3` | enable optional features only if supported | `VulkanRenderer.cpp` | P if the capability dump shows a gap | M3 |
| 23 | SSimco `9f72963d` | CafeSystem pause/resume | `CafeSystem.*`, `coreinit_Thread.cpp` | P (PS-button menu) | M7 |
| 24 | SSimco `e43871fa` | swkbd callbacks | `swkbd.*` | P (on-screen keyboard without wx) | M7 |
| 25 | SSimco `7d04612d` | atomic `WindowHandleInfo` | `WindowSystem.h` | Only if the surface is set from another thread (not in this design) | — |
| 26 | SSimco `54f043c0` | fcontext fiber | — | Fallback only if the asm fiber fails | — |
| 27 | Cemu-nx `VKRGuestBufferCache`, `e859511e`, `6bea7614` (guest-memory import) | GPU reads imported guest memory | renderer | R as an M9 experiment. `VK_EXT_external_memory_host` works on the console (`PSGopher/docs/history/porting-analysis.md:54`). Credit NaGaa95 and the Cemu-NX2 source `dcfa572f` (not investigated). | M9 |
| 28 | Cemu-nx emulation fixes not in upstream (`ae747ed5`, `092761d5`, `49f2411c`, `e2a5a272`, `685f3e92`, `bf5d6dc6`, `ec6780bd`, `8d836372`, `84e7e8fd`, `ff385391`, `037f9761`, AX set `45404a04`…, `14627bd1`, `0161f6ac`, H.264 `6cebb905`/`005039cf`) | — | various | Evaluate each against upstream PR status; prefer waiting for upstream | M10 |
| 29 | Cemu-nx LSFG/Mako/Deko3D, CemuExtend, Cemu-GP | — | — | **—** | — |
| 30 | Mesa: owner series 0001-0020 | see §3.2 | `ps5/patches/mesa/` | as §3.2 | M3/M9 |

---

## 5. Press5elect reuse matrix

All files below were read or grep-confirmed in the local checkouts (VERIFIED). Their behaviour on hardware is
the owner's record (`01` §0).

| Subsystem | Best existing reference | Reusable implementation (files / functions) | Required adaptation for Cemu |
|---|---|---|---|
| **PS5 platform** | Crux2 (newest full title, 2026-12-15) + PSFlycast CRT/threads | `Crux2/ps5/src/platform.c` (`platform_init` → `ps5_klog_capture_stderr`, `sceSystemServiceHideSplashScreen`; `catchReturnFromMain` → `sceSystemServiceLoadExec("exit")`); `Crux2/ps5/elevation/*` (USB, BlackBearReloaded GPL-3.0+); `Crux2/ps5/frontend/ps5_thread_layout.*` (`cpuset_setaffinity`, CPUs 0–12), `ps5_priority.*` (`scePthreadSetprio` by NID); `PS5SystemModules::FindFunction` (`ps5_keyboard.cpp:132-172`); `PSFlycast/shell/ps5/runtime/ps5_crt.cpp`, `ps5_threads.cpp` | New title ID/`param.json`. Thread map: 3 Espresso core threads on 3 separate physical cores, the Latte thread on a 4th, compile/audio/IO on the rest (INFERRED, to measure). No `exit()`. |
| **Vulkan/RADV** | PSSwanStation/PSFlycast (driver series); Crux2 (renderer integration) | `PSSwanStation/ps5/patches/PS5_Mesa/*` + `BASE`; `PSFlycast/shell/ps5/build-radv-psflycast.sh` (`EXPECTED_TREE`); Crux2 `ps5.patch` `VKLoader.cpp` (:20833-20881) and `VKSwapChain::CreateDisplaySurface` (:21074-21258); `PSFlycast/core/rend/vulkan/vulkan_context.cpp:207-335` (`ps5display::`); `Crux2/ps5/frontend/ps5_host.cpp:2498-2595` (RADV env) | `VulkanAPI` ICD branch; display surface; `WindowSystem` sizes; thread caps; `MESA_SHADER_CACHE_DIR` + egid |
| **CPU/JIT** | owner `exec.h` users | `PSSwanStation/src/common/jit_code_buffer.cpp:46-51,151` and `Crux2/ps5/frontend/ps5_native_loader.cpp:35` (`ps5_exec_allocate`/`ps5_exec_release`) | On-demand thunks (§2.2); exec chunks through `MemMapperPS5`; MXCSR (§2.3) |
| **GPU resources / memory** | Crux2 + LCS | `Crux2/ps5/common/PS5HostSys.cpp:41-45,132-296` (`ps5_vrange_reserve`, `ps5_shm_create/map/unmap`, `PS5_SHM_KEEP_RESERVED`, GPU-window avoidance); `LCS/src/core/memory.cpp:60-70,133-140` (4 GiB window, `ps5_vrange_commit`); Mesa series (PSSwanStation numbering) 0018 (memory returned before allocating), 0017 (top-down direct memory) | `MemMapperPS5`. Budget: guest about 1.2–1.7 GiB committed (`02` §4) + jump table + exec + Cemu's Vulkan pools (`Vk/VKRMemoryManager.cpp:255-319`; 164 MiB buffer cache) within about 12 GiB direct. `VK_EXT_memory_budget` logging. |
| **Input** | Crux2 | `Crux2/ps5/frontend/ps5_input_source.cpp:89-115` (120-byte sample: motion, touch), `:372-405` (`scePadSetMotionSensorState` NID `clVvL4ZDntw`, `scePadSetTriggerEffect` NID `2JgFB2n9oUM` via `FindFunction`), `ps5_aim_logic.h`; pad open/retry (`platform-contracts.md` "The pad") | New `PS5PadControllerProvider/Controller` (`ControllerBase`: `raw_state`, `get_motion_sample`, `has_position/get_position`, rumble); default controller profiles |
| **Audio** | Crux2 | `Crux2/ps5/frontend/ps5_audio_stream.cpp:49-65,321-345` (port + worker blocking in `sceAudioOutOutput`, 256-frame grain, fallback) | `IAudioAPI` subclass. TV: stereo default (the 8-channel path "has not been heard on a console", Crux2 header). DRC: mixed into TV by default, or DualSense speaker as a setting. `FeedBlock` must not block. |
| **Filesystem** | Crux2 | `ps5_platform.cpp:52,707-732` (data dir), `:830-884` (storage list); `ps5/broker/*` + `frontend/ps5_broker.cpp`; `offload.h` use in `ps5_disc.cpp:22` (`ps5_offload_*`); 0777/0666 policy (`files-and-io.md`) | `ActiveSettings::SetPaths` mapping (ARCHITECTURE §4.10); write policy (§9) |
| **Build system** | Crux2 scripts + PSSwanStation CMake toolchain | `Crux2/ps5/tools/{setup-sdk.sh,bootstrap.sh,check-sources.sh,link-title.sh,build.sh}`; `PSSwanStation/ps5/toolchain.cmake`; `PSFlycast/shell/ps5/ps5-toolchain.cmake`; Crux2 `stage-notices.py`, `make-release-zip.py`, PGO scripts | CMake PS5 mode; all deps static; LTO on |
| **Diagnostics** | Crux2 | `ps5_platform.cpp:234-348` (boot log in RAM, written on crash/stall/request, `.previous.log`), `ps5_crash.cpp` (own crash stack, registers, frame-pointer walk, `watchdog.txt`), `ps5_profiler.cpp`, `test-run.txt` protocol, `ps5/tools/run.sh`; PSFlycast `ps5_perf.cpp` (speed = emulated clock vs console clock) | Cemu log sink → boot log. Speed metric from emulated time (Cemu's `PPCTimer` vs console clock). Jump-table fault decode (libretro `PPCRecompiler_lookupTableFaultInfo`). |
| **Frontend** | Crux2/PSFlycast ImGui "big picture"; alt PSSwanStation `PS5_VKHomebrewUI` | `Crux2/ps5/frontend/bigpicture/bp_*.cpp` (library, settings model from `settings-inventory.json`, quick menu; PC preview `ps5/tests/bigpicture`) | Cemu's ImGui is 1.89.5 WIP (submodule `f65bcf48`); PSFlycast's is 1.92.6. Bump Cemu's imgui and replace `io.NavInputs` (`imgui/imgui_extension.cpp:171-189`). Rows mapped to `CemuConfig`. |
| **Upscaling** | Crux2 compute FX; RTE; RexGlue FSR4 | Crux2 `fsr1.glsl` passes; `press5elect/rte` (`rte::vk::Host`, `scheduler.defined/touched/frameEnd`); `PS5_RexGlue/thirdparty/ps5-fsr4/*` | FSR1 as an opt-in output filter; RTE opt-in (§8); FSR2/3/4 not reachable (§8) |

---

## 6. Dependency analysis

| Dependency | Pin / source | Needed | Licence | Notes |
|---|---|---|---|---|
| Cemu | upstream main `2a7f632d` | yes | MPL-2.0 (no "Incompatible With Secondary Licenses" notice in `src/`; grep) | File-level copyleft; may be combined with GPL code (MPL §3.3) |
| PS5_PayloadSDK (`ps5platform`) | `88d6e41` (main, 2026-11-17; = Crux2 pin) | yes | GPL-3.0-or-later (`ps5-release/licensing.md`); SDK libc/libc++ permissive | Report 01's `611893f` vs `88d6e41` question: `main` is `88d6e41` |
| PS5_Vulkan (link recipe, CRT, packaging tool, `libc.prx`, console tools) | `7f492b4c` (main, 2026-11-10; = Crux2 pin) | yes | GPL-3.0-or-later parts | PSSwanStation carries patches over it (→ `1e273629`, not on GitHub) |
| PS5_Mesa / RADV | `25771336` + series (§3.2) | yes | MIT (+ Mesa's notices); the HDR10 framebuffers after VLC for PS5 are GPL-3.0 | — |
| PS5_VulkanTemplate | main `91179df` (2026-10-10) | reference only (platform skeleton) | MIT; built title is GPL-3.0 | PSWin README names `b577e950`, which was not fetchable from `main`: UNKNOWN, owner question |
| BlackBearReloaded boilerplate pieces (elevator) | via Crux2 | optional (USB) | GPL-3.0-or-later | — |
| glslang | Cemu pins 15.1.0 (`vcpkg.json` overrides); owner builds 16.6.0 (OGBox) / 16.7.0 (PSSwanStation) | yes | BSD-3/MIT/Apache-2.0; Bison-generated grammar under GPL-3.0+ with Bison exception | Policy: try newest (16.x); fall back to 15.1.0 on API break |
| Boost (headers + nowide; program_options optional) | newest | yes | BSL-1.0 | Boost.Filesystem unused (drop) |
| fmt ≥ 12.1 | newest | yes | MIT | — |
| zlib, zstd | newest | yes | zlib; BSD (dual GPLv2) | — |
| OpenSSL 3 (libcrypto, libssl) | newest 3.x | yes (hashing in core; SSL for online) | Apache-2.0 | Crux2 `build-deps.sh` builds it |
| curl | newest | link-time (nlibcurl, online) | curl (MIT-style) | Online is off by default; still linked |
| pugixml, glm, tinyxml2 (in tree) | newest | yes | MIT, MIT, zlib | — |
| ZArchive (submodule `d2c71773`) | submodule | yes (`.wua`) | **MIT-0** (VERIFIED: `LICENSE` at pin) | — |
| imgui (submodule `f65bcf48` = 1.89.5 WIP) | bump to newest release | yes | MIT | Bump needs `imgui_impl_vulkan.cpp` and `imgui_extension.cpp` changes |
| Vulkan-Headers (submodule `01393c3`) | submodule | yes | Apache-2.0/MIT | — |
| ih264d (in tree) | — | yes (H.264) | Apache-2.0 | SSSE3/SSE4.2 intrinsics: fine on Zen 2 |
| Noto shared fonts (in tree) | — | yes | SIL OFL 1.1 | — |
| wxWidgets, GTK3, X11, SDL3, cubeb, libusb, hidapi, bluez, libzip, RapidJSON, libpng, discord-rpc, OpenGL | — | **no** | — | Off in the PS5 build. libpng: stray include in `Renderer.cpp:9`. |
| Crux2/OGBox/PSFlycast code reused | owner | yes | GPL-3.0-or-later with the 7(b) attribution term ("Crux2 by Press5elect", `Crux2/ps5/frontend/ps5_clock.h:1-4`) | Owner's own |
| cemu-libretro, Cemu-nx, SSimco code | see §4.2 | partial | MPL-2.0 (exclude nx GPL-3.0 `third_party`) | Credit authors |

**Licence conclusion (RECOMMENDATION; distribution is an owner decision, OPEN-QUESTIONS Q2):**

- The distributed title links `libps5platform.a` (GPL-3.0-or-later), so it is GPL-3.0-or-later as a whole
  (`ps5-release/licensing.md`).
- Every Cemu-derived file stays MPL-2.0, and its source is shipped. MPL-2.0 without the Exhibit B notice is
  GPL-compatible.
- **New PS5 files:**
  - Files derived from Cemu files: `SPDX-License-Identifier: MPL-2.0`, `Copyright (c) 2026 Press5elect`, plus the
    original authors' credit.
  - Original platform/frontend files: `GPL-3.0-or-later` with a 7(b) attribution term naming Press5elect,
    as Crux2 does.
- `LEGAL.txt`, `licenses/`, `components.json` per `ps5-release/licensing.md`.
- **Excluded:** Cemu-nx `third_party/lsfg-vk` (GPL-3.0 plus a proprietary DLL at run time), Mako, and any
  part of unknown licence.

---

## 7. Keys, system files, minimum boot requirements

(VERIFIED, `02` §6 spot-checked.)

- **Nothing Nintendo-owned is bundled. No keys, firmware, system titles or games are ever shipped.** No
  release or test artefact may contain user keys, `otp.bin`/`seeprom.bin`, or dumps.
- **Formats that need no user keys:**
  - extracted titles (`code/`, `content/`, `meta/`);
  - `.wua` (ZArchive);
  - NUS packages (`title.tmd` + `title.tik` + `.app`). The title key is decrypted with a common key that is
    hard-coded in upstream Cemu source (`Cemu/ncrypto/ncrypto.cpp:342`). This ships as part of Cemu's own
    source, and is an owner/legal awareness item (OPEN-QUESTIONS Q3).
- `.wud`/`.wux` need the user's disc keys in `keys.txt`, or a `<image>.key` file beside the image
  (`Filesystem/FST/KeyCache.cpp:63-111`, `FST.cpp:195-226`). Upstream makes a new, empty keys.txt when it
  cannot open the one there: that must not happen here, since it loses the user's keys.
- Fonts: OFL Noto replacements are bundled (`bin/resources/sharedFonts`). Real dumps are preferred if the
  user supplies them (`CafeSystem.cpp:286-360`).
- `otp.bin`/`seeprom.bin`: online only. Online is off by default.
- **Minimum to boot a commercial title:**
  - `eboot.bin` + `sce_module/libc.prx` + `sce_sys/`;
  - Cemu `resources/` (sharedFonts, gameProfiles/default);
  - a writable data directory;
  - one title in a supported format.
  - The MLC skeleton (`CreateDefaultMLCFiles`: `usr/title/…`, `sys/title/0005001b/1005c000/content/{language,country}.txt`)
    and the default account 80000001 are created on first start.

---

## 8. Upscaling assessment

- **What exists at output time (VERIFIED):** only the colour scan-buffer view
  (`LatteRenderTarget_copyToBackbuffer(LatteTextureView*, bool)`, `HW/Latte/Core/LatteRenderTarget.cpp:893-999`).
  There is no depth, no motion vectors, no jitter, no camera and no history. Wii U games render with matrices
  in uniform registers that Cemu does not interpret.
- **FSR1 (EASU+RCAS): feasible now.**
  - It is an extra output shader in the existing selection, next to Cemu's bilinear/bicubic/Hermite
    (`RendererOuputShader.h:20-74`).
  - Sources: Crux2 `fsr1.glsl`, RTE's FSR1 SPIR-V.
  - **Opt-in. The default stays upstream's.**
- **Internal resolution:** graphic packs (upstream mechanism). The default is native, i.e. the original look.
- **FSR2/3/4: not reachable generically.**
  - The owner's FSR4 runtime (`PS5_RexGlue/thirdparty/ps5-fsr4/ps5_fsr4.h:13-19`) wants colour, depth,
    motion vectors and jitter.
  - RexGlue's integration feeds a flat depth and zero motion with `reset=1` every frame, so it is a spatial
    upscale (`PS5_RexGlue/src/ui/vulkan/vulkan_presenter.cpp:2849-3180`).
  - Cemu could use FSR4 the same way, as an **Experimental** spatial filter. Its INT8 pass tables (46 MB) are
    generated by a script absent from the checkout, and its console GPU cost is undocumented.
  - True temporal FSR would need per-game shader work: out of scope.
- **Frame generation** (the owner's MihawkGen): an enhancement. Not in this roadmap. Owner decision
  later; never a default.
- **HDR10:** the Wii U is SDR. HDR output (Mesa HDR10 patch, `param.json attribute`) is opt-in at most.

## 9. RTE assessment

- RTE (`press5elect/rte`, GPL-3.0-or-later + attribution) borrows the app's device, records compute into the
  app's command buffers, and never submits or waits (README; `01` §13).
- **Hook points in Cemu (INFERRED, `04` §C4):**
  - `texture_loadSlice` (`Vk/VulkanRenderer.cpp:3586`) → `defined`, keyed by `texDataHash2`;
  - texture destruction → `released`;
  - descriptor build (`VulkanRendererCore.cpp:738-745`) → `touched`. Caveat: descriptor sets are cached by
    hash and must be invalidated when a view is swapped;
  - start of `SwapBuffers` → `frameEnd`;
  - `retire` → `ReleaseDestructibleObject`.
  - Render targets (`isUpdatedOnGPU`) are skipped.
- **Fit:** Wii U textures are small and BC-compressed, which RTE keeps compressed.
- **Cost:** on the single graphics ring its GPU time adds to the frame. OGBox's claim is a 0.04–2.3 ms range
  per image-making frame.
- **Verdict:** feasible, an **enhancement**, opt-in, after M9. Its upscaled textures change the look, so it is
  never a default. Pass no `VkPipelineCache`, so there are no NVMe writes (OGBox `handover.md:777`).

## 10. Write budget and NVMe wear (design summary; ARCHITECTURE §4.11)

The console throttles a title to about 2 MiB/s after about 1.3 GiB (`ps5-porting/files-and-io.md` "Write
speed").

| Writer | Current behaviour (VERIFIED) | Plan |
|---|---|---|
| Cemu's driver pipeline cache `shaderCache/driver/vk/<tid>.bin` | whole `vkGetPipelineCacheData` blob rewritten about 15 s after any change (`Vk/VulkanRenderer.cpp:2359-2475`) | It duplicates RADV's disk cache (INFERRED). **PS5 default: not written.** A setting re-enables it as write-once at title exit. An A/B of cold vs warm second boot decides (TESTING §5.6). |
| Transferable shader/pipeline caches | append-only `FileCache` | keep (they drive warm-up); small |
| Precompiled SPIR-V cache | append on compile | keep |
| RADV disk cache | per compiled shader | keep; size-capped; location selectable |
| `log.txt` + boot log | file per title | held in RAM, written on crash, 15 s stall, exit, or request (Crux2 model) |
| `title_list_cache.xml`, `settings.xml` | rewritten on scan/save | write only when the content changed (hash compare) |
| Recompiler dump, crashdump, debug dumps | off by default | forced off on PS5 |
| Large writes (WUA conversion, NUS install, cache import) | — | through `offload.h` or the write broker (OPEN-QUESTIONS Q6) |

The boot log reports bytes written per session per writer. That number is the acceptance metric.
