# Cemu-PS5: proposed architecture

Date: 2026-12-20. Status: **proposal**. Nothing below is implemented. Labels: VERIFIED / INFERRED /
RECOMMENDATION / UNKNOWN-needs-console. The citations and the reasoning behind each decision are in
`FEASIBILITY.md`; this file describes the shape.

Design rules (firm requirements):

- A native PS5 ELF on the owner's stack. No Linux compat layer, no streaming, no libretro.
- Track upstream Cemu `main` with regular merges.
- Accurate defaults. Every speed-for-accuracy trade is a named opt-in setting.
- Every test switch is a front-end setting.
- A Crux2-style boot log and crash report in the title folder.
- Minimal writes to internal storage.
- The PC build keeps working.
- No invented PS5 APIs. Every SCE or `ps5platform` name is cited in FEASIBILITY §5 or below; anything else is
  marked UNVERIFIED.

---

## 1. Repository strategy

**Decision: a fork that keeps upstream's history** (`github.com/Press5elect/Cemu-PS5`, branch `main`).

- **Tracking upstream.** Upstream `main` is merged in regularly, at least for every upstream release or
  monthly, whichever is sooner. It is never rebased or force-pushed (`ps5-porting/forks.md` "Working in it").
  Remotes: `origin` = the fork, `upstream` = `cemu-project/Cemu` with its push URL disabled.
- **Where PS5 code lives.** All PS5 code goes in **new files**:
  - `src/platform/ps5/` for C++ that compiles into the title;
  - `ps5/` for build tooling, dependency patches, packaging, notices, tests and docs.
- **Upstream files.** Edits there are minimal guarded hunks (§8), each with a `// PS5:` comment stating the
  reason.
- **Why not the alternatives:**
  - Crux2's single 53,877-line `ps5.patch` over a pin is hard to rebase (`01` §11).
  - A wrapper repository with numbered patches falls behind upstream in the same way.
  - A merge-fork is what PSFlycast does (`Merge Flycast dev <rev>`), and it matches the owner's fork rules:
    "Upstream is merged in, never rebased onto", "PS5 changes are marked".
- **Each upstream merge is a recorded event.** The merge commit names the upstream revision. `HISTORY.md` gets
  an entry. The host tests run, including the init-sequence drift check (§4.1). Then a console regression run
  follows (TESTING §7).
- **Upstreaming.** Changes that are not PS5-specific (feature gating, write-if-changed, GamePad composite
  layouts, thread caps) are written so they could go upstream. Proposing them upstream is the owner's choice.
- **Dependencies.**
  - Stack projects are **sibling checkouts** (`../PS5_PayloadSDK`, `../PS5_Vulkan`, `../PS5_Mesa`), each
    overridable by an environment variable (Crux2 convention, `Crux2/docs/dev/building.md`).
  - Every dependency is pinned by full revision or SHA-256 in one file, `ps5/deps.lock`.
  - `ps5/tools/check-sources.sh` compares the pins with `git ls-remote`/release feeds and reports newer
    revisions before every build (Crux2 `ps5/tools/check-sources.sh`).
  - Mesa patches not yet in PS5_Mesa live in `ps5/patches/mesa/` (`BASE`, `NNNN-*.patch`, `EXPECTED_TREE`,
    as PSFlycast).
  - Cemu's own submodules stay submodules. Bumping one (imgui) is a normal commit.
  - Third-party libraries are cross-built from pinned release tarballs into `.deps/ps5/` (ignored) by
    `ps5/tools/build-deps.sh`.

## 2. Directory tree

```text
Cemu-PS5/                          (upstream tree unchanged, except §8)
├─ CMakeLists.txt                  guarded: CEMU_PS5 mode
├─ CMakePresets.json               NEW: pc-release, pc-debug, ps5-release, ps5-debug, pc-ps5abi
├─ src/
│  ├─ (upstream: Cafe/ Cemu/ Common/ config/ input/ audio/ util/ imgui/ gui/ resource/ main.cpp …)
│  └─ platform/ps5/                NEW, all PS5 C++
│     ├─ CMakeLists.txt            target CemuPS5Platform + executable CemuPS5
│     ├─ sys/                      crt.cpp, threads.cpp (MXCSR-inheriting wrap), thread_layout.*, priority.*,
│     │                            system_modules.* (FindFunction by NID), clock.{h,c}, exit.cpp, paths.*
│     ├─ memory/                   MemMapperPS5.cpp (MPL-2.0), budget.*  (exec/direct accounting)
│     ├─ fiber/                    FiberPS5.cpp (MPL-2.0), fiber_switch.S
│     ├─ cpu/                      AbiThunks.{h,cpp} (MPL-2.0; on-demand MS→SysV thunks), fp_env.*
│     ├─ vulkan/                   VulkanLoaderPS5.cpp, DisplaySurfacePS5.cpp, RadvEnv.cpp, CapabilityDump.cpp
│     ├─ audio/                    AudioStream.* (ring, mix, pause, counts; PS5AudioAPI is in src/audio)
│     ├─ input/                    PadSource.* (the pad hub as Cemu's controllers see it), PadMath.* (sticks,
│     │                            touch, motion, light bar maths; PS5PadController is in src/input/api/PS5Pad)
│     ├─ display/                  GamePadLayout.{h,cpp} (layout maths), cursor overlay
│     ├─ frontend/                 App.cpp (main loop), Init.cpp (headless init, §4.1), WindowSystemPS5.cpp,
│     │                            ui/ (ImGui big picture: library, settings, quick menu, keyboard),
│     │                            settings/ (PS5 settings model + inventory), titles/ (game management)
│     ├─ storage/                  write_policy.*, offload_writer.*, broker_client.*, elevation client
│     └─ diag/                     bootlog.*, crash.cpp, watchdog.*, profiler.*, testrun.*, perf.*
├─ ps5/
│  ├─ deps.lock                    every pin (Cemu upstream, SDK, PS5_Vulkan, PS5_Mesa(+series), libs)
│  ├─ cmake/ps5-toolchain.cmake    x86_64-sie-ps5 through PS5_Vulkan/tooling/prospero-clang18
│  ├─ patches/mesa/                BASE, 0001-…, EXPECTED_TREE, README.md (credits)
│  ├─ tools/                       bootstrap.sh, check-sources.sh, build-deps.sh, build-radv.sh, build.sh,
│  │                               link-title.sh, package.sh, deploy.sh, run.sh, symbolize.sh,
│  │                               stage-notices.py, check-notices.py, make-release-zip.py, check-init-drift.py
│  ├─ sce_sys/                     param.json, icon0.png, pic0.dds, pic1.dds (owner-supplied art, used as-is)
│  ├─ elevation/ broker/           helper payloads (from Crux2/OGBox)
│  ├─ notices/components.json      every shipped part
│  ├─ tests/                       host tests (run-host-tests.sh), mock_platform.cpp, fixtures
│  └─ docs/                        this folder; research/; dev notes
└─ dist/<TITLE_ID>/                build output (ignored)
```

## 3. Build system

**Three configurations from one tree.**

| Preset | What | Toolchain | Notes |
|---|---|---|---|
| `pc-release` / `pc-debug` | Upstream desktop Cemu (wx), unchanged | host | Proves the guards do not break upstream. CI builds it on every push. |
| `pc-ps5abi` | Desktop Cemu, Linux x86-64, with `CEMU_PS5_ABI_ON_HOST=ON`: `ATTR_MS_ABI` empty and the PS5 thunks plus `FiberPS5` used on the PC | host clang | Exercises the PS5 CPU path on a PC (host test of M4b). INFERRED feasible: the thunks and the asm fiber are plain SysV x86-64. |
| `ps5-release` / `ps5-debug` | The title | `ps5/cmake/ps5-toolchain.cmake` | `CEMU_PS5=ON` |

**CMake PS5 mode (`CEMU_PS5`, set by the toolchain file):**

- Forces the subsystem options off: `ENABLE_VCPKG`, `ENABLE_WXWIDGETS`, `ENABLE_SDL`, `ENABLE_CUBEB`,
  `ENABLE_OPENGL`, `ENABLE_DISCORD_RPC`, `ENABLE_HIDAPI`, `ENABLE_LIBUSB`, `ENABLE_BLUEZ`, `ENABLE_WAYLAND`,
  `ENABLE_FERAL_GAMEMODE`, the GDB stub, `ALLOW_PORTABLE`.
- Skips `find_package(X11/GTK3)` and the unused `libzip`, `RapidJSON`, `PNG`, `Boost.filesystem`.
- Drops the `VK_USE_PLATFORM_XLIB/XCB` defines.
- Does not link `execinfo` (the platform layer provides `backtrace`, `platform-layer.md`).
- Selects `src/platform/ps5` implementations for Fiber, MemMapper, SystemInfo and ExceptionHandler.
- Builds the executable from `src/platform/ps5/frontend/App.cpp` instead of `main.cpp`.

**Compiler flags:**

- Mandatory (`toolchain.md`): `-femulated-tls -fno-plt -fno-stack-protector -fdenormal-fp-math=ieee`.
- Added: `-fno-omit-frame-pointer -ffunction-sections -fdata-sections -march=znver2 -ffp-contract=off` (the last: PC Cemu's
  floating-point results, no fused multiply-add).
- LTO on in Release. Upstream already enables IPO, and the owner's titles use it.
- PGO later (Crux2 pipeline), M9.

**Link:**

- `ps5/tools/link-title.sh` follows Crux2's: `radv_link_recipe` from `PS5_Vulkan/tools/radv-link.sh`, then
  `prospero-lld` (LLD ≥ 21; `Crux2/docs/dev/building.md`), then `ps5-native-tool link`, then
  `ps5-native-tool self --sign`, then the `libc.prx` sha256 check (`ps5-homebrew/title-packaging.md`).
- Keep `llvm-pie.elf` and `symbols.txt` for crash symbolisation.

**Dependencies:** cross-built static archives, pinned in `deps.lock`, through the SDK's `prospero-*`
wrappers (FEASIBILITY §6). glslang is built with HLSL off.

**Build identity:**

- `build-identity.txt` holds the source revision, a dirty flag, every pin and the compiler.
- Its digest is line 2 of the boot log (Crux2).
- `PS5_RELEASE=1` refuses a dirty tree.

**PC development build:** upstream's documented build, unchanged (BUILD.md), plus `pc-ps5abi`. The ImGui
frontend can also be built for the PC in a window (`ps5/tests/frontend-preview`, after Crux2's
`ps5/tests/bigpicture/preview.cpp`) to iterate on UI without a console (RECOMMENDATION, M2/M7).

## 4. Per-subsystem design

Each subsystem lists: upstream source touched / Press5elect reference / modifications / new files /
dependencies / tests.

### 4.1 PS5 platform: start-up, exit, init sequence, threads

- **Upstream touched:** none for the entry point; `main.cpp` is not compiled. `util/helpers/helpers.cpp`
  (core count cap, guarded).
- **Reference:**
  - `Crux2/ps5/src/platform.c:47-56,82-90`;
  - `PSFlycast/shell/ps5/runtime/ps5_crt.cpp`, `ps5_threads.cpp`;
  - `Crux2/ps5/frontend/ps5_thread_layout.cpp:32-68`, `ps5_priority.cpp:33-35`;
  - the init order from Cemu-nx `WindowSystemSwitch.cpp` (~L533–700).
- **Design:**
  1. CRT start: `ps5_fp_ieee()`. Thread creation is wrapped so MXCSR is inherited (2 MiB direct-memory stacks
     from the link recipe; Espresso core threads ask for more if needed).
  2. `main`, in order:
     - `ps5_klog_capture_stderr("cemu")`;
     - boot log start;
     - `sceSystemServiceHideSplashScreen()`;
     - paths (§4.10);
     - `setenv` for RADV (`MESA_SHADER_CACHE_DIR`, egid fix);
     - a **headless init** that copies `CemuApp::OnInit` and `CemuCommonInit` (`main.cpp:117-161`):
       `ActiveSettings::SetPaths`, `CreateDefaultCemuFiles`/`CreateDefaultMLCFiles` equivalents, config load,
       `ActiveSettings::Init`, `LatteOverlay_init`, `CemuCommonInit` steps;
     - `InitializeGlobalVulkan`;
     - renderer and surface creation;
     - the frontend loop.
  3. `check-init-drift.py` runs at every upstream merge. It extracts the call sequence of `CemuCommonInit`,
     `CemuApp::OnInit` and `MainWindow::FileLoad` and compares it with `Init.cpp`, failing on any difference.
     This replaces moving that code in upstream files.
  4. Exit: `CafeSystem::ShutdownTitle`/`Shutdown`, flush the boot log, then `sceSystemServiceLoadExec("exit",
     NULL)` from `catchReturnFromMain`. Never `exit()` (`platform-contracts.md`). **As built (bug hunt 1):**
     `HeadlessShutdown` joins the title list's refresh thread first (`CafeTitleList::JoinRefresh`, a `PS5:`
     hunk), so its cache is never left half written. The `exit`/`_exit`/`_Exit` wraps end the same way
     (report, `fflush` for `exit`, `LoadExec("exit")`, wait); only `abort` keeps the libc's.
  5. Thread map, through `cpuset_setaffinity` (logical CPUs 0–12; 2n/2n+1 share a core):
     - the 3 OSSched core threads, one physical core each;
     - the Latte thread on a 4th core (6–7);
     - everything else on 8–12: the recompiler worker, the shader and pipeline compile threads, sound, the driver's own.
     - **As built (`cpu/ThreadLayout`):** from the moment a game's stored shaders are loaded until the game ends; the
       loading has all 13. Always on, no setting. Pipeline compile threads but the first run at priority 730, all others
       at 700 (`pthread_setschedparam`; the lower number runs first).
- **New files:** `sys/*`, `frontend/Init.cpp`, `frontend/App.cpp`, `frontend/WindowSystemPS5.cpp`.
- **Dependencies:** `ps5platform/{fp,klog,libc,kernel}.h`.
- **Tests:** host — init-drift check, thread-layout mask maths. Console — boot-log lines for the splash
  hidden, MXCSR per thread and the affinity applied.

### 4.2 CPU / JIT

- **Upstream touched:**
  - `Common/precompiled.h`: `ATTR_MS_ABI` empty `#if defined(__PROSPERO__) || defined(CEMU_PS5_ABI_ON_HOST)`.
  - `HW/Espresso/Recompiler/BackendX64/BackendX64.cpp`: SysV prologue (`mov rcx,rdi; mov rdx,rsi`) in
    `PPCRecompilerX64Gen_generateEnterRecompilerCode`; the `call_imm` and `MACRO_HLE` emitters call
    `CemuPS5_AbiThunk(target)` (as built, M4b: the macro `PPCREC_HOST_CALL_TARGET`).
  - `Cafe/OS/libs/coreinit/coreinit_Thread.cpp:27-31`: DAZ clear, guarded; at a core thread's start
    `CemuPS5_PlaceCoreThread` (M4b); the main core's idle loop leaves at `OSSchedulerEnd` (M4a, below).
  - `config/ActiveSettings.cpp`: `GetCPUMode` falls back to `cpu_mode` (CPU › Mode) where the PC falls
    back to Auto; `DumpRecompilerFunctionsEnabled` is false (M4b).
  - `HW/Espresso/PPCTimer.cpp`: TSC frequency from the platform, guarded.
- **Reference:** FEASIBILITY §2; the two calling conventions' own documents.
- **Design:**
  - Thunks are generated on demand into one exec region and cached by target pointer (FEASIBILITY §2.2).
  - The force-interpreter path stays available.
  - CPU mode default is upstream's multi-core recompiler once M4b passes. Before then the interpreter is
    forced, with an on-screen note.
  - The recompiler dump is off.
  - The boot log records: thunk count, exec bytes, jump-table blocks committed, MXCSR.
  - **As built (M4, 2026-12-21).** `cpu/AbiThunks.*`: one thunk per call target, made on first use under
    a lock and kept for the process (252 bytes in a 256-byte slot; 64 KiB executable chunks from
    MemMapper, which on the console is `GuestMapper`'s executable regions); the thunk saves the MS-x64
    callee-saved registers the SysV callee may clobber (RDI, RSI, XMM6–15), moves RCX/RDX/R8/R9 to
    RDI/RSI/RDX/RCX and keeps RSP 16-byte aligned. In practice the recompiler makes 3 (the HLE entry and
    two helpers). `cpu/JitState.*`: core thread *i* is pinned to processors 2*i* and 2*i*+1
    (`cpuset_setaffinity`, the title's processors 0–12), and the boot log's `jit:` lines give the mode,
    the thunks, the executable regions and bytes, the jump table's committed KiB (`GuestMapper::CommittedBytesIn`)
    and each core's processors and MXCSR. They are logged while the program runs, because
    `PPCRecompiler_Shutdown` gives the jump table back at the title's end. CPU mode: CPU › Mode, Cemu's
    `cpu_mode` (Auto by default, which is upstream's multi-core recompiler); the interpreter is no longer
    forced. The force-interpreter path stays: CPU › Mode › Single-core interpreter.
  - **The CPU test (M4a).** `frontend/GuestRun` runs a Wii U program headless through Cemu's own
    standalone-RPX path (`PrepareForegroundTitleFromStandaloneRPX`, `LaunchForegroundTitle`, the guest's
    `exit()` → `OSShutdownThread` → `ShutdownTitle`; a renderer that draws nothing, `HeadlessRenderer`,
    while no launcher renderer exists). `frontend/CpuTest` runs `ps5/tests/guest`'s program from
    `/data/cemu/tests/` with Debug › CPU Test Program, reads its OSReport lines from Cemu's log
    (`frontend/GuestTestReport`) and writes the results to the boot log. The setting runs once: it is
    turned off and saved before the program starts, and L1 and R1 held at start skip it (bug hunt round
    3). The run writes nothing to storage: `PS5:` hunks in `CafeSystem.cpp` and `LatteShaderCache.cpp`
    leave out PDM's play time (`PlayStats.dat`) and the shader cache for a test program, and make
    `ShutdownTitle` one at a time (the run's time limit against the program's own exit).
  - **An upstream hang (fixed, M4a).** When a program exits while no other guest thread can run, the main
    core sits in `__OSThreadCoreIdle`, whose loop never checks `sSchedulerActive`, so `OSSchedulerEnd`
    waits for it for ever (a game never gets there: it ends through the system's own threads). The
    `PS5:` hunk makes the idle loop switch back to the scheduler fiber, as `__OSThreadSwitchToNext` does.
- **New files:** `cpu/AbiThunks.*`, `cpu/fp_env.*`.
- **Tests:**
  - Host: `pc-ps5abi` runs the upstream recompiler unit paths and boots a homebrew RPX on the PC with thunks.
  - Host: a thunk test that calls each thunk with sentinel values in all MS-x64 callee-saved and argument
    registers, then checks preservation, argument mapping and 16-byte alignment.
  - Console: M4 acceptance (ROADMAP).

### 4.3 Memory mapper

- **Upstream touched:** `src/util/CMakeLists.txt` (select `MemMapperPS5.cpp`, guarded). Optionally port
  libretro `f6388d6e` hunks in `MMU.cpp/.h`, `PPCRecompiler.cpp`, `BackendX64.cpp/.h` (M10).
- **Reference:** `Crux2/ps5/common/PS5HostSys.cpp:41-45,132-296`;
  `LCS/src/core/memory.cpp:60-70,133-140`.
- **Design:**
  - Implements `MemMapper::{ReserveMemory, AllocateMemory, FreeMemory, GetPageSize}` on
    `ps5_vrange_reserve`/`ps5_vrange_commit`/`ps5_shm_*`/`ps5_exec_allocate`.
  - Every reservation is placed outside `[0x2_0000_0000,0x3_0000_0000)` and `[0x40_0000_0000,0x80_0000_0000)`.
  - Commits are rounded to the 64 KiB direct unit.
  - Each 16 KiB page has a state (free, reserved, or committed with its protection), so a commit, a change of
    protection and a decommit mean what they mean on Linux.
  - **As built (M2):** `memory/GuestMapper.*` holds the logic on the platform layer's calls only, so
    `ps5/tests/mapper_test.cpp` runs it against `mock_platform.cpp`; `MemMapperPS5.cpp` is a thin adapter.
    Reservations start at 64 GiB and must lie below 1 TiB, outside both windows (a range the layer places
    in one is given back and the next hint tried). The layer's `ps5_vrange_decommit` re-protects the
    decommitted part of a partly covered 64 KiB unit with the unit's last protection; GuestMapper sets those
    pages again from its table (no access). Decommitted pages come back zero (as Windows' `MEM_DECOMMIT`).
    Executable memory without a reservation is `ps5_exec_allocate` near the title's code.
  - **As built (bug hunt 1):** the hint is the lowest gap in [64 GiB, 1 TiB) between the live reservations,
    the high GPU window and the platform heap's range (`PS5_HEAP_HINT`, 16 GiB, and where `ps5_heap_stats`
    says it went), so a range given back is used again; it is never below 64 GiB. A hint the layer will
    not give (the layer refuses a taken hint and places the range from 16 GiB, PROBE.md) marks that space
    held by someone else; the marks are dropped when no gap is left without them. A commit the layer
    fails part of the way is rolled back; a decommit goes unit by unit, so the table stays true.
  - `FreeMemory(decommit)` returns direct memory.
  - `P_RWX` goes to `ps5_exec_allocate`.
  - Out-of-memory: the boot log records the largest free block and an on-screen message is shown.
  - `budget.*` reports direct, flexible (`ps5_heap_stats`) and exec use to the boot log and the overlay.
- **Tests:**
  - Host: `mock_platform.cpp` (Crux2's pattern) for reserve/commit/free, page-table state and placement
    rules.
  - Console: the boot log shows guest ranges committed, the 4 GiB + 512 MiB reservations placed, and no
    mapping inside the GPU window (UNKNOWN-needs-console, RISKS R03).

### 4.4 Fibers

- **Upstream touched:** `src/util/CMakeLists.txt` (select `FiberPS5.cpp`).
- **Reference:** `PS5_RexGlue/include/rex/thread/fiber.h:61-71` (why not
  `ucontext`).
- **Design:**
  - The asm switch saves RBX, RBP, R12–R15, RSP, MXCSR and the x87 CW, with no syscall.
  - 2 MiB stacks in direct memory, with a guard page.
  - An alternate signal stack.
  - The `Fiber` API is unchanged.
  - **As built (M2):** `fiber/FiberContext.*` (the switch and first frame), `fiber/FiberPS5.cpp`; each stack
    is 2 MiB committed in a reservation of its own above a 64 KiB unit left reserved (the guard); the
    thread's signal stack comes from `diag/crash` (`UseSignalStack`, freed by a thread key's destructor
    when the thread ends); compiler barriers only around the switch. Up to 8 stacks given back are kept
    committed for the next guest threads (no reservation or commit under the scheduler's lock).
  - **MXCSR of a new fiber (M4).** A fiber's first frame used to carry its creator's MXCSR. The guest
    threads' fibers are made by the thread that starts the title, which on the console runs with DAZ
    and FTZ (`0x9fe0`), so a guest thread's first run would have had DAZ on. A new fiber now starts with
    `GuestMxcsr` (FTZ on, DAZ off unless Debug › Denormals Are Zero), as Cemu sets on its core threads.
    On a Linux PC glibc's `swapcontext` switches MXCSR too, so the PC's fibers carry `0x1f80`; Windows
    fibers do not switch it at all.
- **Tests:** host — a fiber ping-pong test with MXCSR and callee-saved register checks, run under ASan/TSan.
  Console — a guest-thread switch soak in M4a.

### 4.5 Timers

- **Upstream touched:** `util/highresolutiontimer/HighResolutionTimer.cpp` (frequency 1e9 on PS5,
  guarded); `PPCTimer.cpp`.
- **Reference:** `Crux2/ps5/frontend/ps5_clock.{h,c}` (TSC clock, re-checked each second), linked as the
  title's `clock_gettime`.
- **As built (M2):** `sys/clock.{h,c}` is Crux2's clock with Cemu-PS5's names; `link-title.sh` wraps
  `clock_gettime`. `HighResolutionTimer` reads `cemu_ps5_monotonic_ns()` at 1 GHz on PS5 (tested before
  BSD); `PPCTimer_estimateRDTSCFrequency` returns the kernel's reported rate when it is believable (else
  Cemu's 3 s measurement).
- **Tests:** host — `ps5/tests/clock_test.cpp` (Crux2's cases). Console — the boot log shows the TSC frequency,
  the clock check results, and emulated-time drift over 30 minutes.

### 4.6 Vulkan

- **Upstream touched:**
  - `Vk/VulkanAPI.{h,cpp}`: ICD branch, KHR_display entries, Xlib/XCB excluded under `__PROSPERO__`.
  - `Vk/VulkanRenderer.{h,cpp}`:
    - instance extensions and `GetDevices`;
    - `CreateFramebufferSurface` display branch;
    - compile-thread caps through `helpers.cpp`;
    - driver pipeline-cache write policy hook (§4.11);
    - hide vsync mode 3.
  - `gui/interface/WindowSystem.h`: `Backend::PS5Display`.
- **Reference:** Crux2 `ps5.patch` `VKLoader`/`VKSwapChain` hunks;
  `ps5-homebrew/vulkan-on-radv.md`.
- **Design:**
  - **Display mode:** chosen at start from a front-end setting (*Video › Output*: 2160p / 1440p / 1080p;
    59.94 Hz default; 119.88 Hz only when `param.json` requests it and the user enables it).
  - **One renderer at a time (revised 2026-12-21, `research/07` §1):** there is never more than one Vulkan
    device and one swapchain. Cemu's `VulkanRenderer` cannot live for the whole process: its constructor and
    `Initialize()` depend on the running title (pipeline cache, title workarounds), `Initialize()` is not safe
    to call twice, and `LatteThread_Exit` deletes `g_renderer` after every title. So the launcher creates a
    renderer for its own UI (ImGui inside it), destroys it before a title starts, the title gets a fresh one
    (as wx does), and the launcher's comes back after the title ends. If tearing down and re-creating
    the display proves unstable or slow on the console, the fallback is a title restart per game (Q8).
  - **`RadvEnv.cpp`:** sets `MESA_SHADER_CACHE_DIR` and the RADV knobs from settings. Every knob is a
    front-end setting, not an env file.
  - **`CapabilityDump.cpp`:** at the first start, or on request, writes every extension, feature, format
    (BC1–5, D24S8) and memory heap that Cemu checks, plus `present_wait`, to `capabilities.txt` in the title
    folder.
- **As built (M3, 2026-12-21; built only):**
  - RADV is linked whole; Cemu's loader asks `vk_icdGetInstanceProcAddr(NULL, …)` for the global commands
    and the instance for the rest, `vkGetDeviceProcAddr` included (`VulkanAPI.cpp`, `PS5:`).
  - `vulkan/Display.cpp` makes the `VK_KHR_display` surface for the mode's size (3840x2160, 2560x1440,
    1920x1080 at 59.94 Hz); `SwapchainInfoVk::Create` makes a new surface when the size asked for is not the
    surface's (R05). The swapchain adds `TRANSFER_SRC` for the screenshot. FIFO only.
  - The setting is Graphics › Display Resolution (Cemu's words, not *Video › Output*).
  - **Corrected 2026-12-21:** M3 said 119.88 Hz is not offered. That was wrong: the driver lists 59.94 Hz
    modes only because the title never asked for more. The driver offers 119.88 Hz to a title whose
    `param.json` declares it (`attribute3` bit 0x40; mine has 0x80040, as Crux2's and OGBox's) when the
    output takes the mode. Graphics › Refresh Rate (60 Hz (recommended), 120 Hz) and Graphics › Variable
    Refresh Rate (VRR) now decide it before the renderer is made (`vulkan/Refresh.cpp`, Crux2's switches:
    `PS5_VIDEOOUT_59HZ`, `PS5_VIDEOOUT_PARAM_JSON`, `PS5_VIDEOOUT_VRR`), and `vulkan/Display.cpp` takes the
    119.88 Hz mode when it was asked for and is listed. Holding a 59.94 Hz guest's frames for two
    refreshes at 119.88 Hz (`SetGuestPacing`) is done from M6: `frontend/GameSession` calls it at the game's
    first picture and sets it back after the game.
  - `RadvEnv.cpp`: `MESA_SHADER_CACHE_DIR` = `/data/cemu/cache/radv` (Mesa's single-file database: written
    with `fwrite`, so the write accounting counts it as `driver cache`), TMPDIR, and the effective group set to
    the real one (Mesa refuses a cache otherwise). No other RADV knob is set.
  - The Vulkan pipeline cache file is not kept (`CemuPS5_DriverPipelineCacheFile()` → false): RADV's own
    cache holds the compiled shaders, so a second copy would only add writes.
  - `GetPhysicalCoreCount` returns 4 (the cores a title gets): 3 pipeline threads, 2 shader threads.
  - The launcher constructs Cemu's `VulkanRenderer` itself (`frontend/LauncherDisplay.cpp`) and reaches its
    frame through `vulkan/RendererAccess` (a friend class, `PS5:` in `VulkanRenderer.h`).
  - Vsync mode 3 is not hidden yet; the launcher does not offer Cemu's vsync setting.
- **Tests:** console — capability dump, display create/destroy, FIFO pacing at 59.94 Hz and 119.88 Hz, cold-cache
  start (TESTING §5.1b, §5.4, §5.6).

### 4.7 Audio

- **Built (M7, 2026-12-21; PC-tested only).**
- **Upstream touched:** `src/audio/IAudioAPI.{h,cpp}` (enum `PS5AudioOut`, factory cases, the devices);
  `src/audio/CMakeLists.txt`; `src/audio/PS5AudioAPI.{h,cpp}` (new, GPL-3.0-or-later).
- **Reference:** `Crux2/ps5/frontend/ps5_audio_stream.cpp`; `platform-contracts.md`
  "Audio".
- **Design:**
  - `platform/ps5/audio/AudioStream` is the ring between Cemu's blocks (576 frames, 12 ms) and AudioOut's
    grains (256 frames at 48 kHz). The host test drives it.
    - It starts once Cemu's latency (`audio_delay`, in blocks) is queued, and again after an underrun.
    - If the queue's low point over a quarter of a second is more than a grain past the latency, it leaves
      out one frame a grain until it is back. This holds A/V sync when the audio clock is a little slower
      than the guest's.
    - A full ring drops the block, as Cemu's own backends do.
    - Paused, it gives silence and takes nothing.
  - One output thread per open port, blocking in `sceAudioOutOutput`. The TV and the GamePad each open
    their own port, and the console mixes them.
  - The devices:
    - Default Device: a main port;
    - DualSense Speaker: port type 4, one channel, the first player's user (the values in the public audio headers of OpenOrbis
      and shadPS4);
    - Disabled.
  - Surround is mixed to stereo (the centre and surrounds at -3 dB, LFE left out), since the main port is
    opened as stereo.
  - Cemu's settings are used as they are: Latency, and Device, Channels and Volume for the TV and the
    Gamepad. Settings › Audio edits Cemu's `config.xml` values. Cemu's default leaves the GamePad's sound
    Disabled; whether to default to the speaker is owner question Q9.
  - The boot log has:
    - `audio: AudioOut ready`;
    - each port's open;
    - a line a minute with underruns;
    - each port's close, with its blocks, underruns, drops, trims, most queued and paused grains.
    Nothing is logged per frame.
  - The pause: `IAudioAPI::SetPaused` on every open API.
- **Tests:** host: `audio_test` (TESTING §2.4). Console: TESTING §5.9 steps 1–3 and 7.

### 4.8 Input: DualSense, gyro, touch, rumble

- **Built (M7, 2026-12-21; PC-tested only).** What differs from the design below:
  - The controllers read the launcher's pad hub (`ui/PadHubPS5`, one slot per logged-in user, the
    starting user first) through `input/PadSource.h`, not pads of their own.
  - The DualSense touch pad's click is the GamePad's + (right half) or − (left half). The Screen Toggle
    is an In-Game Menu entry.
  - There is no cursor mode.
  - The PS button opens the In-Game Menu, which pauses, by reading the console's status every 250 ms
    (Crux2's `SystemMenuOver`).
  - Rumble and motion keep Cemu's defaults (0%, off).
  - The defaults are made by `frontend/InputSetup.cpp` at the launcher and when a game starts, only for
    players with no profile.
  - The remap UI is Cemu's Input settings (`ui/Controllers`). The pause is `CafeSystem::PauseTitle`.
  - The Wii U software keyboard is typed on with the pad (`swkbd_ps5State`/`swkbd_keyInput`).

- **Upstream touched:** `src/input/api/InputAPI.h` (enum `PS5Pad`), `ControllerFactory.cpp`,
  `InputManager.cpp` (`create_provider`), `src/input/CMakeLists.txt`.
- **Reference:** `Crux2/ps5/frontend/ps5_input_source.cpp:89-115` (120-byte sample: buttons, sticks,
  triggers, orientation, acceleration, angular velocity in rad/s, two touch points), `:372-405` (motion
  enable `scePadSetMotionSensorState` NID `clVvL4ZDntw`; adaptive triggers NID `2JgFB2n9oUM` through
  `FindFunction`); `ps5_aim_logic.h`; Cemu
  `VPADController::update_touch` (`VPADController.cpp:187-235`).
- **Design:**
  - `PS5PadControllerProvider` enumerates logged-in users (`sceUserServiceGetLoginUserIdList`) and opens pads
    with `scePadOpen` (10×100 ms retry). It ignores samples with bit `0x80000000`.
  - `PS5PadController : ControllerBase`:
    - `raw_state` (buttons/axes/triggers);
    - `has_motion/get_motion_sample`: gyro in rad/s, accel in g, axes converted to Cemu's SDL convention
      and verified against a PC DualSense through SDL on the same rig;
    - `has_position/get_position` from touch point 0;
    - rumble through `scePadSetVibrationMode(2)` + `scePadSetVibration`;
    - light bar per player.
  - **GamePad touch mapping:**
    - The default is *absolute*: the touchpad area (0..1919 × 0..1079 per the decoded range, to verify)
      maps to the whole GamePad screen through `get_position`. `VPADController` already scales 0..1 to TP
      coordinates.
    - The touch is active while finger 0 is down. The touchpad click is a separate button, *Touch screen
      press*.
    - Opt-in *relative cursor* mode for precise taps: a cursor moved by finger delta or the right stick; the
      click or a mapped button touches.
    - A cursor overlay is drawn on the GamePad image wherever it is visible (§4.9).
  - **Default profiles:** user 1 = GamePad, users 2–4 = Pro Controllers. DualSense touchpad click (left half)
    = *GamePad screen toggle*. A hold-to-show binding exists unbound. All of these can be remapped in the UI.
  - The PS button opens the quick menu (pause through SSimco `9f72963d`).
  - Adaptive triggers: none by default (the original has none).
- **Tests:** host — mapping maths (touch→TP coordinates, gyro unit conversion). Console — input latency in the
  test window, gyro aiming in a motion-aim title, touch accuracy in a touch-driven menu, rumble.

### 4.9 GamePad display layouts and the frontend surface

- **Upstream touched:** `Cafe/HW/Latte/Core/LatteRenderTarget.cpp` (`LatteRenderTarget_getScreenImageArea`
  `:856-891`, the TV/DRC copy at `:1002-1045`), guarded by a generic runtime setting so the change is
  upstreamable.
- **Reference:** upstream swap logic (`LatteRenderTarget.cpp:1015-1037`: `is_screen_active`,
  `is_screen_active_toggle`, `isDRCPrimary`); `libretro:src/libretro/LibretroDRC.h`
  (`LibretroScreenLayout {Tv, GamePad, SideBySide, TopBottom, PictureInPicture}`,
  `LibretroDRC_ComputeViewport`); Cemu-nx `SwitchGamePadLayout {Disabled, PadOnly, Right, Left, Below, Above}`;
  `Vk/VulkanRenderer.cpp:3250-3324` `DrawBackbufferQuad` (viewport rect,
  `clearBackground`).
- **Decision:**
  - **Default:** upstream behaviour. The TV image is full screen and the GamePad is reached by toggle or hold.
    The game profile's `StartWithGamepadView` is respected. This is the accurate default: one display shows
    one Wii U screen at a time, as upstream does without a pad window.
  - **Opt-in layouts (Settings › Graphics › Screen Layout; built 2026-12-22):** side by side, one above the
    other, the second screen in a corner; its position (four corners) and size (20–50%). Which of the two is the
    main one is Cemu's toggle, so "GamePad only" is not a layout of its own. No opacity: a see-through GamePad
    screen helps neither picture.
  - The arithmetic is the port's own (`vulkan/ScreenLayout.h`, plain C++); the layouts are LibretroDRC's and
    Cemu-nx's (credited in the NOTICE).
  - The pictures are drawn as the game sends them, each into its own part of the image (the main one never over the
    second's place), because a game may draw its next picture into the same colour buffer. The first picture of a frame
    fixes the layout for that frame. At the swap the missing screen is drawn from its last picture, then the ImGui
    overlays once. The GamePad's quad uses the GamePad's sRGB flag and gamma.
  - The composite keeps the last DRC `LatteTextureView` alive with `LatteTC_MarkTextureStillInUse` and draws
    two quads into the one acquired image (`04` §C3).
  - No second swapchain (one display and one plane, `04` §B3).
- **Frontend surface:**
  - The frontend draws its ImGui UI through the same renderer and swapchain before a title starts, using the
    existing `DrawEmptyFrame`/`ImguiBegin/End` path (`LatteThread.cpp:162-170`).
  - Ownership is handed to `LatteThread` at `LaunchForegroundTitle` and taken back after `ShutdownTitle`.
  - The handover needs a small guarded hook, or must be done entirely from the frontend thread while
    `LatteThread` is not running (INFERRED; M6 design spike).
  - **As built (M6, 2026-12-21; PC-tested, not run on the console):** the handover is done from the main
    thread while `LatteThread` is not running. The launcher draws "Starting..." and shuts its own renderer
    down; `frontend/GameSession` calls `PrepareForegroundTitle`, makes a new `VulkanRenderer` and its surface at
    the display's size, then `LaunchForegroundTitle`; `LatteThread` initialises and owns it until
    `ShutdownTitle`, and `LatteThread_Exit` deletes it; then the launcher makes its own again. While the game
    runs the main thread only polls the pads (the In-Game Menu) and watches the GPU thread. Four `PS5:` hooks
    (function pointers, null in the stock build): `g_ps5BackbufferHook` (each TV picture: counting, the test
    capture), `g_ps5OverlayHook` (draws the In-Game Menu in Cemu's ImGui overlay pass), `g_ps5GpuStopHook`
    (the GPU thread stopped on an error) and `g_ps5GpuStallHook` (a fence not finished in 10 s). Capture Frame
    adds three, null but for the one frame it records: `g_ps5FrameEndHook`, `g_ps5TvPictureHook` and
    `g_ps5DrawHook` (before and after each draw).
  - **GPU errors (M6):** `Latte_ThreadEntry` catches a `std::exception` (the thread's own `pthread_exit`
    unwind passes), marks the renderer faulted (no submits or fence waits; command buffers count as
    finished), and waits for the stop; the frontend shuts the title down and shows a message. A lost
    device's objects are destroyed as usual (legal in Vulkan). A fence that does not finish is waited for in
    1 s slices and logged, never abandoned (R08).
- **Tests:** console — every layout at 1080p/2160p output, touch hits match the visible GamePad in PiP, no
  extra GPU waits (acquire statistics).

### 4.10 Filesystem, paths, game management

- **Upstream touched:** none for the paths (`ActiveSettings::SetPaths` is called by the frontend). Guarded
  write-if-changed in `TitleList.cpp` (cache) and `CemuConfig` save (INFERRED need; verify upstream
  behaviour first). `KeyCache.cpp`: a keys.txt that cannot be read is never replaced.
- **Reference:** `Crux2/ps5/frontend/ps5_platform.cpp:52,707-884` (data directory and storage discovery),
  `files-and-io.md`, `Crux2/ps5/elevation/*`.
- **Layout (RECOMMENDATION; the folder name is an owner decision, Q1):**

```text
/data/homebrew/<TITLE_ID>/        (= /app0) eboot.bin, sce_sys/, resources/ (Cemu data dir, read-only use),
                                   boot logs, crash reports, capabilities.txt, symbols.txt
/data/<data-folder>/              user data (ActiveSettings user_data/config/cache):
   config/settings.xml (Cemu's, with the launcher's <Launcher> and <Diagnostics> sections; M2),
   config/controllerProfiles/, config/gameProfiles/
   mlc01/                         Wii U NAND: saves, installed updates/DLC, accounts
   keys.txt                       user-supplied, never shipped
   graphicPacks/  cafeLibs/  (user-supplied)
   cache/shaderCache/transferable|precompiled/   cache/radv/   (location selectable)
   games/                         default game folder (others added in the UI)
/mnt/ext0, /mnt/ext1, /mnt/usbN   extra game folders and optional cache location (USB through elevation)
```

- **Formats:** extracted folders, `.wua`, `.wud`/`.wux` (+ keys), NUS. Updates and DLC are found by title ID
  in game folders or the MLC (`CafeSystem.cpp:760-845`; only the first AOC is mounted, an upstream
  limitation).
- **Game management (UI):**
  - library from `CafeTitleList`, with base/update/DLC grouping (`GameInfo2`);
  - per-title profile editor (game profiles; SSimco `b9febc42` if needed);
  - save list (`CafeSaveList`);
  - NUS-to-MLC install and WUA conversion as background jobs through the large-write path (§4.11).
- **Permissions:** 0777 folders, 0666 files, repaired at start (`files-and-io.md`). The home
  folder is `/data/cemu` (`frontend/Init.cpp`: config `/data/cemu/config`), the data folder is the one the
  player chose (`storage/DataFolder.h`; user data, and the cache in its `cache/`; `/data/cemu` until one is
  chosen), Cemu's data path is the title folder. Made with umask 0; repair of older files not done.
- **Tests:** host — path builder, case-insensitive lookup (upstream). Console — every format boots, an update
  and a DLC mount, save → quit → reload.

### 4.10a Network shares, USB drives and Settings > Folders

Games run from network shares and USB drives, and the player chooses game folders, the MLC folder and the
system files from any folder (the way Crux2's Settings › Folders does it). Three parts, all under
`__PROSPERO__`/`CEMU_GUEST_TEST_HOST` so the stock PC build is untouched.

- **The virtual file layer (`src/platform/ps5/vfs`, from Crux2's VFS, OGBox's `ogbox_shares` and
  Porpoise).** A share path (`/smb/<name>/...`) is not one `std::filesystem` or `std::fstream` can open. A
  thin `ps5::vfs` layer (`CemuVfs.h`) sits in front of Cemu's few game-data paths, and each asks it first
  when `ps5::vfs::IsVirtual(path)` is true (cheap when nothing is mounted):
  - `FileStream` (`FileStream_unix.*`): a virtual path opens read-only through a `ps5vfs_reader` (16 lazy
    256 KiB blocks); a write on a USB drive goes through the exFAT move-aside (below).
  - the title list scan (`TitleList.cpp`) and `TitleInfo`'s format check: folder listing, `exists` and
    `is_regular_file` over the layer; a `.wua` on a share is read through `ZArchiveReader::OpenFromCallback`
    (a positioned-read callback; the patch is `ps5/patches/ZArchive`, applied to the build copy).
  - the host file device (`fscDeviceHostFS.*`): virtual directory listing; writes refuse virtual paths.
  - `KeyCache.cpp`: a `keys.txt` that lives on a share is left untouched (never rewritten, never emptied).
  SMB and NFS are libsmb2 and libnfs (newest `master`, pinned in `deps.lock`, built by `build-deps.sh`
  with `setsockopt` renamed to the layer's so each socket gets large TCP buffers — OGBox — or a share reads
  at ~18 MB/s). The backends and the libraries reference each other, so they link as a separate static
  library (`CemuPS5VfsNet`) with a link group on the PC; the console's `link-title.sh` already groups
  everything. Shares live in `network.cfg` (`ps5_shares`: one path line each, its own account in it when it
  has one, its name in a `#@ name` comment above). They are mounted at `/smb/<name>` at the start, before
  the scan, so a game folder that points into a share is found. On exFAT (USB) a rename onto an existing
  file can report success and keep the old one, so a replaced file is moved aside first and the new one
  checked in place (`ps5::vfs::ReplaceFile`, `NeedsMoveAside`).
- **Leaving the sandbox (`src/platform/ps5/elevation`, `sys/Sandbox.cpp`; §4.1).** The title
  sees only its sandbox; the console mounts USB drives under `/mnt`. The elevation helper (Crux2's, with
  OGBox's step callback and root refcount trade) raises the title's capability through `elfldr`
  (127.0.0.1:9021, protocol v2, 16 tries), run first in `main()` on the one thread before any worker, unless a
  safety file (`/data/cemu/usb-off.txt`, `elevation-off.txt`) forbids it. Search USB Drives does not decide it: that
  setting only says whether the drives are searched for games. It then finds `/mnt/usb0..7` and
  `/mnt/ext0/1` and keeps them for `Init.cpp` to add as scan paths. The SDK's own elevation (`ps5platform`
  Lapy) reaches only `/data`, so the helper stays the path for `/mnt` (OPEN-QUESTIONS). Nothing exits the
  process; after a failed elevation USB is unreachable, `network.cfg` (mode 0600, written outside the sandbox by
  another user) cannot be read, and downloads fail; the boot log says so.
- **Settings › Folders (`ui/Folders.*`, `frontend/FolderServices.*`; FRONTEND).** The launcher (no Cemu
  headers) reaches Cemu through `IFolderServices`: game paths and the MLC folder (Cemu's config, saved with
  Cemu's own handle; a change rebuilds the scan paths and refreshes), the shares (`ps5_shares`, the layer's
  mounts), the file system (`ps5::vfs`, so a share or a USB drive is browsed like the console's storage),
  and the system files. Testing a share, finding the local file servers and copying a system file in run on
  a thread and are polled each frame. The system files (`keys.txt`, the four shared fonts, `otp.bin`,
  `seeprom.bin`) are copied once into the data folder, atomically (a `.new` file flushed with `fsync`, then
  renamed) and never written empty, with write-if-changed so the internal NVMe is written only when a file
  is actually picked; the shared fonts override the MLC's system title.

### 4.11 Write policy (internal NVMe)

- **Upstream touched:** `Vk/VulkanRenderer.cpp:2359-2475` (driver pipeline cache: a guarded hook, `PS5: save
  policy`); `Cemu/Logging/CemuLogging.cpp` (file sink redirected to the boot log, guarded).
- **Design (`storage/WritePolicy.*`, `storage/WriteWraps.cpp`; M2):**
  - Counted by wrapping `write`, `pwrite`, `writev`, `fwrite`, `fputs`, `fprintf`, `vfprintf`, `fputc`,
    `putc_unlocked`, `fputwc` at the link; `open`/`fopen` note which writer a descriptor is (boot log,
    settings, title list cache, caches, mlc01, keys.txt, other). A save through a temporary file
    (`settings.xml_<n>.tmp`, `title_list_cache.xml__tmp`) counts as its file. Only regular files count;
    writes inside the system libc are not seen twice. A descriptor number used again never carries the
    last file's writer: `close`, `socket`, `pipe`, `accept`, read-only opens forget it, `dup`, `dup2` and
    `fcntl(F_DUPFD)` copy it, and since `fclose` is the RADV recipe's wrap, a number a FILE had is marked
    so a bare write or an `fdopen` through it finds it again.
  - XMLConfig's saves (`settings.xml` and the other XML settings; `PS5:` hunk in `config/XMLConfig.h`,
    `storage/SaveFile.cpp`) rename the new file into place only when the stream's error state, `fflush`,
    `fsync` and `fclose` all succeeded; the replaced file is kept as `<file>.bak` (a rename, no extra
    write) and read when the file cannot be (bug hunt round 3).
  - A normal start writes: nothing but what changed. The MLC's write test file only at the first start;
    `settings.xml` at the first start and when a setting changes; `ActiveSettings::SetPaths`' write test
    (a file made and deleted in three folders) only at a first start (`PS5:` hunk); `title_list_cache.xml`
    only when the serialized list differs from the file (`PS5:` hunk in `StoreCacheFile`).
  - Per session, the boot log prints bytes written per writer.
  - Defaults: FEASIBILITY §10.
  - Writes above 64 MiB per job, or a running total near 1 GiB, go to the large-write path:
    - `ps5platform/offload.h` (`ps5_offload_*`, used in `Crux2/ps5/frontend/ps5_disc.cpp:22`), or
    - the write broker payload (`Crux2/ps5/broker`, from OGBox);
    - the order is chosen by Q6. If neither is available, the job runs with a warning that speed will drop
      after the burst.
- **Tests:** console — bytes written in a 30-minute session with a cold cache, and with a warm cache.
  Acceptance in TESTING §5.6.

### 4.12 Configuration

- Upstream `settings.xml` (`CemuConfig`) stays the store for Cemu settings.
- Settings Cemu does not have live in `settings.xml` too, in sections of their own named in Cemu's style
  (`<Launcher>`, `<Diagnostics>`; FRONTEND.md "Settings and their names"; no `ps5.ini`):
  - display mode;
  - layouts, touch mode;
  - thread layout;
  - RADV knobs;
  - write policy;
  - test switches.
- **Settings inventory:** one inventory file, `frontend/settings/inventory.json` (after Crux2
  `settings-inventory.json`), lists every row: key, store, default, the accuracy note ("Accurate" /
  "Speed-for-accuracy trade" / "Enhancement" / "Test"), and the help text.
  - A host test fails if a default marked as a trade or an enhancement is not the accurate value.
  - A host test also fails if an env var or file switch exists without a row.
- **Test switches are settings.** A *Testing* section holds:
  - force interpreter;
  - DAZ A/B;
  - boot log always written;
  - watchdog;
  - capability dump;
  - test run (game, seconds, screenshot, profile).
  - The Crux2 marker files (`test-run.txt`, `watchdog.txt`) stay only as the console harness's input,
    written by the PC tool and deleted after use. The user never edits a file.

### 4.13 Logging and diagnostics

- **Reference:** `Crux2/ps5/frontend/ps5_platform.cpp:234-348`, `ps5_crash.cpp`, `ps5_profiler.cpp`,
  `Crux2/docs/dev/debugging.md`; PSFlycast `ps5_perf.cpp`.
- **Boot log** (`cemu-boot.log`, previous run kept as `cemu-boot.previous.log`):
  - Line 1: the title and version. Line 2: the build identity digest.
  - Then every start-up step with its result:
    - SDK/driver pins;
    - MXCSR per thread;
    - memory placement and budgets;
    - capability summary;
    - display mode;
    - pad and audio open;
    - paths and free space;
    - title chosen and its format, update and DLC;
    - CPU mode, thunk count;
    - shader and pipeline cache counts;
    - the first frame.
  - Driver stderr is prefixed `radv:`. Cemu's own `cemuLog` lines are included.
  - `perf:` lines once a minute and `slow:` lines while a game runs (`diag/PerfStats.h`; TESTING §6).
  - **Write policy:** the log is kept in RAM and written on a crash, on a failed start, when a test run
    asks (`run.sh`), or when the user picks *Save the log* (Crux2 since OGBox 0.0.7); Debug > Boot Log:
    Always writes it at every exit. M2 changed "on exit" to this, so a second start writes ≤ 64 KiB. The
    15 s stall watchdog comes with the display (M3).
  - Cemu's own log (`cemuLog_*`) goes into the boot log as `cemu:` lines; there is no `log.txt`
    (`CemuLogging.cpp`, guarded; `diag/cemu_log.cpp`).
- **Crash reporter:**
  - Its own crash stack.
  - Signal, fault address, and registers from `ps5platform/context.h` (`mc_rip`).
  - Frame-pointer walk as ELF offsets.
  - On a thread that runs a PPC core, the guest's side (`diag/GuestCrash.cpp`, upstream's
    `ExceptionHandler_LogGeneralInfo` layout, written without allocating or blocking): the OSThread, the guest
    address that faulted and its MMU range, IP and LR with module and offset, the 32 registers, the backchain
    from r1, and the PPC thread list. If the fault RIP is inside recompiled code, the guest function comes from
    `PPCRecompiler_ps5FindFunctionByHostAddress` (a host-to-guest scan of the recompiler's function storage,
    the lock only tried); the recompiler keeps no map from a host instruction to a guest one, so the
    report names the function, not the instruction.
  - The last 200 log lines.
  - Appended to the boot log, so one file explains a run. Symbolised by `ps5/tools/symbolize.sh` against
    `llvm-pie.elf`.
- **Watchdog:** reports every thread's location on a hang (setting).
- **klog** is a secondary channel only (`ps5_klog_capture_stderr`).

### 4.14 Packaging

- `dist/<TITLE_ID>/` contains:
  - `eboot.bin`, `sce_module/libc.prx`;
  - `sce_sys/{param.json,icon0.png,pic0.dds,pic1.dds}`, with the owner's art used as supplied;
  - `resources/` (Cemu `bin/resources` subset);
  - `sandbox-elevator.elf`, `write-helper.elf` (the shader caches' writes, `ps5/broker`);
  - `symbols.txt`;
  - `LEGAL.txt`, `licenses/` (`components.json`, texts).
- `param.json`:
  - `contentVersion` bumped per release;
  - `attribute3` = 0 by default, or `0x80040` if 120 Hz output is offered.
- Release: one ZIP + `SHA256SUMS`, built from a clean tree (`ps5-release` skill).
- No keys, games, firmware or Nintendo files in the package. **As built:** `stage-notices.py --check`
  allows only an exact list of paths (and the licence texts the parts name), checks the logo's sha256
  and that `build-identity.txt` names this tree's revision with no uncommitted changes. `LEGAL.txt`
  offers the corresponding source at `github.com/Press5elect/Cemu-PS5` at the exact revision (GPL-3.0
  §6(d), MPL-2.0 §3.2): releases carry no source archive.

## 5. Platform abstraction boundaries

```text
             +-------------------------------------------------------------+
             |          src/platform/ps5/frontend  (ImGui big picture)     |
             |  library · settings · quick menu · keyboard · test runner   |
             +----------+---------------------+----------------------+-----+
                        | WindowSystem.h      | CafeSystem / TitleList| CemuConfig / ps5.ini
                        v                     v                      v
+-----------------------------------------------------------------------------------+
|                       UPSTREAM CEMU CORE (unchanged except §8)                    |
|  CafeSystem · RPL loader · coreinit/GX2/AX/... HLE · IOSU · fsc (WUA/WUD/NUS)     |
|  Espresso: interpreter + IML + x64 backend ---- MS-ABI host calls ----+           |
|  Latte: command processor · decompiler · Vulkan renderer              |           |
|  audio: IAudioAPI     input: ControllerProvider/VPAD                  |           |
+----+-----------+-------------+-------------+-------------+------------+-----------+
     | MemMapper | Fiber       | IAudioAPI   | Controller  | VulkanAPI  | thunks
     v           v             v             v             v            v
+-----------------------------------------------------------------------------------+
|  src/platform/ps5: MemMapperPS5 · FiberPS5 · PS5AudioAPI · PS5PadController ·     |
|  VulkanLoaderPS5 + DisplaySurfacePS5 · AbiThunks · clock · threads · diag · storage|
+----+-------------------------+---------------------------+------------------------+
     | ps5platform (exec, shm, heap, fp, klog, context, libc, offload)
     | console exports (SystemService, UserService, Pad, AudioOut, kernel)
     v                         v                           v
  PS5_PayloadSDK fork     RADV + VideoOut WSI (PS5_Mesa via PS5_Vulkan)   payloads (elevator, broker)
```

The boundary rule: the core sees only upstream interfaces (`WindowSystem`, `MemMapper`, `Fiber`, `IAudioAPI`,
`ControllerProviderBase`, `VulkanAPI` table, `ActiveSettings`). Console calls appear only under
`src/platform/ps5` and in the guarded hunks of §8. A gap that is the console's goes to `ps5platform`, not here
(`ps5-homebrew/stack.md`).

## 6. Tests summary

See `TESTING.md`.

- Host:
  - init drift;
  - thunk ABI;
  - fiber;
  - mapper on a mock;
  - clock maths;
  - touch and motion maths;
  - settings inventory rules;
  - notices;
  - the upstream PC build;
  - `pc-ps5abi` boot of a homebrew RPX.
- Console: per milestone.

## 7. PS5/SCE API inventory used by this design

| API | Cited from | Status |
|---|---|---|
| `sceSystemServiceHideSplashScreen`, `sceSystemServiceLoadExec("exit")` | `platform-contracts.md`; `Crux2/ps5/src/platform.c` | owner-verified |
| `ps5_klog_capture_stderr`, `ps5_fp_ieee`, `ps5_exec_allocate/release`, `ps5_vrange_reserve/commit/release`, `ps5_shm_create/map/unmap/destroy`, `ps5_heap_stats/trim`, `ps5_offload_*` | `platform-layer.md`; Crux2/PSFlycast/PSSwanStation/LCS call sites (FEASIBILITY §5) | owner-verified |
| `sceUserServiceInitialize/GetInitialUser/GetLoginUserIdList`, `scePadInit/Open/GetHandle/Read/Close/SetVibrationMode/SetVibration/SetLightBar` | `platform-contracts.md`; `Crux2/ps5/frontend/ps5_input_source.cpp` | owner-verified |
| `scePadSetMotionSensorState` (NID `clVvL4ZDntw`), `scePadSetTriggerEffect` (NID `2JgFB2n9oUM`) via `FindFunction` | `ps5_input_source.cpp:372-405` | owner code; motion values not hardware-verified (`01` §6) |
| `sceAudioOutInit/Open/Output` | `platform-contracts.md`; `ps5_audio_stream.cpp` | owner-verified |
| `sceAudioOutOpen` type 4 (pad speaker), `sceAudioOutSetVolume` | public headers (OpenOrbis `_types/audio_out.h`, shadPS4 `audioout.h`) | **UNVERIFIED on owner stack** |
| `sceKernelGetTscFrequency`, `sceKernelReadTsc` | `Crux2/ps5/frontend/ps5_clock.{h,c}` | owner-verified |
| `cpuset_setaffinity`, `scePthreadSetprio` (NID) | `ps5_thread_layout.cpp:32-68`, `ps5_priority.cpp:33-35` | owner-verified |
| `sceKernelMprotect` | `platform-layer.md` (`exec.h`) | owner-verified |
| `vk_icdGetInstanceProcAddr`, `wsi_videoout_set_queue_depth` | `vulkan-on-radv.md`; Mesa series 0007 (PSSwanStation numbering) | owner-verified |
| `sceKernelJitCreateSharedMemory/MapSharedMemory`, `sceKernelReserveVirtualRange`, `sceKernelAllocateDirectMemory`, `sceKernelSendNotificationRequest`, `sceVideoOutSetFlipRate`, `/download0/etahen_jailbreak` | — | **firmware/HEN-specific: not used** |

## 8. Upstream files touched (complete list) and guard style

**Guard style:**

- In C++, `#if defined(__PROSPERO__)`. Where a `BOOST_OS_BSD`/`BOOST_OS_LINUX || BOOST_OS_BSD` test exists,
  the PS5 branch is placed **before** it, because the PS5 compiler defines `__FreeBSD__`.
- Each hunk starts with `// PS5: <reason>`. Hunks are kept to a few lines; logic lives in
  `src/platform/ps5`, called through a declared hook.
- In CMake, `if(CEMU_PS5)` (and `CEMU_PS5_ABI_ON_HOST` for the PC ABI test). Generic improvements (write if
  changed, feature gating, GamePad layouts) are guarded by runtime settings, not by platform.

| File | Change | Milestone |
|---|---|---|
| `CMakeLists.txt` | `CEMU_PS5` mode, skip X11/GTK3/unused packages, `add_subdirectory(src/platform/ps5)` | M1 |
| `src/CMakeLists.txt` | no `VK_USE_PLATFORM_XLIB/XCB`; `CemuBin` → `CemuPS5` sources; no `execinfo` | M1 |
| `src/Common/CMakeLists.txt` | no `X11::X11`; PS5 exception handler source | M1 |
| `src/util/CMakeLists.txt` | `FiberPS5`, `MemMapperPS5`, `SystemInfoPS5` selection | M1/M2 |
| `src/audio/CMakeLists.txt`, `src/input/CMakeLists.txt` | PS5 sources (done) | M7 |
| `src/audio/IAudioAPI.{h,cpp}`, `src/input/api/InputAPI.h`, `ControllerFactory.cpp`, `InputManager.cpp`, `src/input/emulated/VPADController.cpp`, `ProController.cpp` | `PS5AudioOut`; `PS5Pad` and its provider; Cemu's SDL default mapping for the DualSense (done) | M7 |
| `src/Cafe/HW/Espresso/PPCTimer.cpp`, `PPCState.h`, `src/Cafe/HW/Latte/Core/LatteTiming.cpp`, `LatteRenderTarget.cpp`, `LatteTextureView.cpp` | the guest clock frozen while paused; the last picture redrawn under the pause (done) | M7 |
| `src/Cafe/CMakeLists.txt` | no GL sources (if `ENABLE_OPENGL` does not already cover them), PS5 sources if needed | M1 |
| `src/Common/platform.h` | no X11 includes on PS5 | M1 |
| `src/Common/precompiled.h` | `ATTR_MS_ABI` empty | M1 |
| `src/Common/GLInclude/GLInclude.h`, `glFunctions.h` | X11 guard, only if still included with GL off | M1 |
| `src/gui/interface/WindowSystem.h` | `Backend::PS5Display` | M1 |
| `src/util/helpers/helpers.cpp` | core count for compile pools | M3 |
| `src/util/highresolutiontimer/HighResolutionTimer.cpp` | frequency on PS5 | M2 |
| `src/Cafe/HW/Espresso/PPCTimer.cpp` | TSC frequency from platform | M2 |
| `src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp` | DAZ clear (`:27-31`); core thread placement; the main core's idle loop leaves at `OSSchedulerEnd` | M2/M4 |
| `src/config/ActiveSettings.cpp` | `GetCPUMode` falls back to `cpu_mode`; recompiler dump off | M4b |
| `CMakePresets.json`, `src/Cafe/CMakeLists.txt` (`AbiThunks.cpp` in `CemuCafe`) | `pc-core` and `pc-ps5abi` presets; `CEMU_PS5_ABI_ON_HOST`, `CEMU_GUEST_TEST_HOST` | M4 |
| `src/Cafe/HW/Espresso/Recompiler/BackendX64/BackendX64.cpp` | SysV entry prologue; thunk use at `call_imm`/`MACRO_HLE` | M4b |
| `src/Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.{h,cpp}` | ICD branch; KHR_display entries; guards | M3 |
| `src/Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.{h,cpp}` | instance ext; display surface; driver-cache save hook; vsync 3 hidden | M3 |
| `src/Cafe/HW/Latte/Core/LatteRenderTarget.cpp` | composite GamePad layouts (runtime setting; built) | M8 |
| `src/Cemu/Logging/CemuLogging.cpp` | log sink to boot log | M2 |
| `src/Cafe/Filesystem/FST/KeyCache.cpp` | an unreadable keys.txt is left alone | M5 |
| `src/Cafe/OS/libs/nsysnet/nsysnet.cpp` (`nsysnetPS5.inl`) | the Wii U's socket calls on the console's: host sockets never block, a waiting call sleeps its guest thread only; the Wii U's error numbers; no SIGPIPE | M5, 1.1.0 |
| `src/Cemu/nex/*`, `src/Cafe/IOSU/legacy/iosu_{fpd,act,crypto}.cpp` | the friends service and accounts: no asserts on what a server sends, an end at any moment of a sign-in, online files taken without a restart, no private data in the log | 1.1.0 |
| `src/Cemu/napi/napi_act.cpp`, `napi.h`, `src/Cafe/Account/Account.{h,cpp}` | an account signed in with an id and a password (`ACT_PS5SignIn`, `PS5SetOnline`) | 1.1.0 |
| `src/Cafe/TitleList/TitleList.{h,cpp}` | write the cache only if its content changed; `JoinRefresh` (done: bug hunt 1) | M2 |
| `src/config/ActiveSettings.cpp` | write-access test file only at a first start (done: bug hunt 1) | M2 |
| `src/imgui/imgui_impl_vulkan.cpp`, `src/imgui/imgui_extension.cpp`, `dependencies/imgui` | imgui bump; `NavInputs` → `AddKeyEvent(ImGuiKey_Gamepad*)` | M2/M7 (if Q4 = ImGui) |
| `src/Cafe/CafeSystem.{h,cpp}`, `coreinit_Thread.{h,cpp}` | pause/resume with SSimco's names: the cores stop at a gate in the scheduler (done) | M7 |
| `src/Cafe/OS/libs/swkbd/swkbd.cpp` | the console's keyboard instead of Cemu's ImGui one; its state read (done) | M7 |
| `src/Cafe/HW/MMU/MMU.{h,cpp}`, `PPCRecompiler.cpp`, `BackendX64.{h,cpp}` | libretro `f6388d6e` lifetime | M10 |
| `Core/LatteShaderCache.cpp`, `Vk/VulkanRenderer*.cpp`, `VulkanSurfaceCopy.cpp`, `TextureReadbackVk.cpp` | stored fetch shaders checked before use, copies and readbacks kept inside their images, descriptor pools as needed, a draw after a left-out first draw | M6 |

The expected total is about 25–30 upstream files. Each merge conflict is limited to these hunks.
