# Cemu-PS5: roadmap

Date: 2026-12-20.

**Rule: a milestone advances only when its acceptance criteria pass and no critical blocker is open.** A
blocker is critical if it causes any of the following:

- a crash, hang or GPU fault;
- data loss;
- an accuracy regression against upstream PC Cemu;
- a write-budget violation;
- a licence problem.

Each milestone ends with a `HISTORY.md` entry and an update of the capability table in `TESTING.md`.

Commands marked **(proposed)** call scripts that do not exist yet. Console runs use PS5_Vulkan's
`deploy-title-folder.py` and `run-title.py` (`ps5-console` skill) through the wrapper `ps5/tools/run.sh`
(M2, `--fetch` from M3; not yet run against a console).

## Ordering, and why it differs from the list as given

The order stays M0–M10. **One change: M4 is split into M4a (interpreter execution) and M4b (JIT).**

- **M4a first.** Guest memory, fibers and clocks are proven on the interpreter, so a fault there cannot be
  mistaken for a JIT fault. These pieces are built in M2.
- **M5 and M6 may run on the interpreter while M4b continues.** The JIT is a critical blocker for M9
  (performance), not for M5/M6 correctness.
- **Display before CPU.** M3 (Vulkan) comes before M4 because a capability dump and a presented ImGui frame
  need no guest code. The M3 results also decide renderer risks early.

---

## M0 — Audit and feasibility (DONE 2026-12-20)

- **Deliverables:**
  - research reports `research/01-06`;
  - `FEASIBILITY.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `RISKS.md`, `TESTING.md`, `OPEN-QUESTIONS.md`,
    `HISTORY.md`.
- **Acceptance:**
  - verdict and decisions recorded;
  - pins recorded;
  - owner questions listed.
  - Nothing built.

## M1 — Native PS5 build

- **Deliverables:**
  - `CemuPS5` links into a signed `eboot.bin` and packages as `dist/PPSA99250/`;
  - the PC builds (`pc-release`, `pc-ps5abi`) still build;
  - on the console the title starts, hides the splash, writes the boot log, shows a cleared screen (or
    nothing if M3 is not in yet) and exits through the shell.
- **Scope:** CPU mode forced to the interpreter. JIT disabled at run time. No game.
- **Modify:** `CMakeLists.txt`, `src/CMakeLists.txt`, `src/Common/CMakeLists.txt`, `src/util/CMakeLists.txt`,
  `src/Cafe/CMakeLists.txt`, `src/Common/platform.h`, `src/Common/precompiled.h`, `gui/interface/WindowSystem.h`.
- **Create:**
  - `CMakePresets.json`;
  - `ps5/cmake/ps5-toolchain.cmake`;
  - `ps5/deps.lock`;
  - `ps5/tools/{bootstrap,check-sources,build-deps,build,link-title,package,deploy,run}.sh`;
  - `src/platform/ps5/{CMakeLists.txt, sys/*, frontend/App.cpp, frontend/Init.cpp (stub), frontend/WindowSystemPS5.cpp, diag/bootlog.*, diag/crash.cpp}`;
  - temporary stub `memory/MemMapperPS5.cpp` (reserve only) and `fiber/FiberPS5.cpp` (compiles);
  - `ps5/sce_sys/param.json` (title ID `PPSA99250`, Q1);
  - `ps5/notices/components.json`.
- **Dependencies:** sibling PS5_PayloadSDK `88d6e41`, PS5_Vulkan `7f492b4c`, a RADV release archive (M1 can use
  PS5_Vulkan's own pin; M3 moves to §3.2's base); cross-built static libraries.
- **Risks:** R09 (libc gaps), R12 (dependency cross-build), R13 (LLD ≥ 21).
- **Acceptance:**
  1. A clean `ps5/tools/build.sh` from a fresh clone produces `dist/<ID>/` with `build-identity.txt`.
  2. `pc-release` builds and starts on Linux.
  3. On the console:
     - the title launches;
     - the boot log line 2 matches the build identity;
     - the MXCSR line reads `0x1f80` for the main thread;
     - the exit returns to the home screen with no crash report.
  4. A deliberate crash (*Testing › Crash now*) produces a symbolised report in the boot log.
- **Commands (proposed):**

```bash
ps5/tools/bootstrap.sh                 # sibling checkouts at deps.lock pins, SDK install
ps5/tools/check-sources.sh             # report newer upstream/stack revisions
ps5/tools/build-deps.sh                # static libs into .deps/ps5
ps5/tools/build.sh --preset ps5-release
cmake --preset pc-release && cmake --build --preset pc-release   # PC
ps5/tools/deploy.sh && ps5/tools/run.sh --until 'boot: exit' --fetch cemu-boot.log
```

### M1 initial implementation task breakdown (ready to execute)

| # | Task | Output | Done when |
|---|---|---|---|
| 1 | Branch policy: on `Press5elect/Cemu-PS5` `main`, add the `upstream` remote (push disabled); record the base `2a7f632d` in `ps5/deps.lock` | remote config, lock file | `git merge-base HEAD upstream/main` = `2a7f632d` |
| 2 | Re-check every pin (Cemu, PS5_PayloadSDK, PS5_Vulkan, PS5_Mesa, PS5_VulkanTemplate, library releases) and take the newest | `deps.lock` updated, `HISTORY.md` note | `check-sources.sh` reports no newer revision |
| 3 | `ps5/cmake/ps5-toolchain.cmake`: compiler via `PS5_Vulkan/tooling/prospero-clang18`, sysroot, the mandatory flags, `CEMU_PS5=ON`, `CMAKE_SYSTEM_NAME` choice recorded (does `BSD` get set?) | toolchain file | a trivial `try_compile` passes; `__PROSPERO__` and `__FreeBSD__` seen |
| 4 | `ps5/tools/build-deps.sh`: zlib, zstd, OpenSSL 3, curl, fmt, pugixml, glm, Boost headers + nowide, glslang (newest; fallback 15.1.0) as static archives, reusing Crux2 `build-deps.sh` and OGBox `build-glslang.sh` recipes | `.deps/ps5/{include,lib}` | each archive's `__emutls_v` check passes (`toolchain.md`) |
| 5 | CMake PS5 mode: guarded hunks in the root, `src`, `Common`, `util` and `Cafe` CMake files (ARCHITECTURE §8); `CMakePresets.json` | configure succeeds for `ps5-release` and `pc-release` | both configure with no X11/GTK lookup on PS5 |
| 6 | Source guards: `platform.h` (X11), `precompiled.h` (`ATTR_MS_ABI`), `WindowSystem.h` (`Backend::PS5Display`), and any `BOOST_OS_BSD` branch that breaks (log each in `HISTORY.md`) | compiling core | `CemuCafe`, `CemuCommon`, `CemuUtil`, `CemuConfig`, `CemuInput`, `CemuAudio`, `imguiImpl` compile for PS5 |
| 7 | Stubs to link: `MemMapperPS5` (reserve via `ps5_vrange_reserve`, commit via a direct-memory helper), `FiberPS5` (compile-only placeholder that asserts), `SystemInfoPS5`, null audio, no input provider | link succeeds | `llvm-pie.elf` produced |
| 8 | `sys/crt.cpp` + `sys/threads.cpp`: `ps5_fp_ieee()`, MXCSR-inheriting thread wrap (from PSFlycast) | — | host build of the wrap compiles; console MXCSR line |
| 9 | `frontend/App.cpp`: `ps5_klog_capture_stderr`, boot log, `sceSystemServiceHideSplashScreen`, paths, exit through `catchReturnFromMain` → `sceSystemServiceLoadExec("exit")` | — | console: home screen comes back |
| 10 | `diag/bootlog.*` + `diag/crash.cpp` from Crux2 (`ps5_platform.cpp:234-348`, `ps5_crash.cpp`), build identity line, in-RAM policy | boot log | console: crash test produces a symbolised report |
| 11 | `ps5/tools/link-title.sh` (Crux2 recipe), `package.sh` (`param.json` validation, `libc.prx` sha256, notices staging), `symbols.txt` | `dist/<ID>/` | `ps5-native-tool self --inspect` passes |
| 12 | Host tests skeleton: `ps5/tests/run-host-tests.sh` (UBSan/ASan), init-drift checker stub, settings-inventory checker stub; CI workflow for `pc-release` + host tests | CI green | runs on push |
| 13 | Console run: deploy, launch, fetch log, exit; record the result in `HISTORY.md` and the TESTING capability table (Build verified → Runtime verified for "start/exit") | evidence | M1 acceptance met |

---

## M2 — Platform abstraction and filesystem (BUILT 2026-12-21; host tests pass; console acceptance not run)

- **Status (2026-12-21).** Everything below is implemented and builds; `ps5/tests/run-host-tests.sh` passes on
  Linux. Not run on a console, so the console acceptance is open. The ImGui bump was done with M3 (v1.93.1).
  Built where the list says so: `memory/GuestMapper.*` under `MemMapperPS5.cpp`;
  `fiber/FiberContext.*` and `FiberPS5.cpp`; `sys/clock.*` (Crux2's); `cpu/fp_env.*`;
  `storage/WritePolicy.*` and `WriteWraps.cpp`; `diag/cemu_log.cpp`; `diag/selftest.*`;
  `frontend/{Init, LauncherConfig, TestRequest}.*`; `ps5/tools/run.sh`; the host tests and
  `ps5/tools/check-init-drift.py`. The Debug settings (Boot Log, Platform Self-Test, Denormals Are Zero)
  are the launcher's rows; `run.sh --setting` passes the same switch for one run.

- **Deliverables:**
  - real `MemMapperPS5` (direct memory, placement, decommit, exec);
  - `FiberPS5` (asm);
  - clocks (Crux2 `ps5_clock`, PPCTimer TSC frequency, `HighResolutionTimer` at 1 GHz);
  - MXCSR policy (`coreinit_Thread.cpp` DAZ clear);
  - paths and data folder;
  - write policy and accounting;
  - log sink;
  - the full headless init (`Init.cpp`) through `CafeSystem::Initialize`, title list scan and save list.
- **Modify:**
  - `util/CMakeLists.txt`;
  - `HighResolutionTimer.cpp`;
  - `PPCTimer.cpp`;
  - `coreinit_Thread.cpp`;
  - `CemuLogging.cpp`;
  - imgui bump (if Q4 = ImGui): `dependencies/imgui`, `imgui_impl_vulkan.cpp`, `imgui_extension.cpp`.
- **Create:** `memory/*`, `fiber/*`, `sys/clock.*`, `storage/*`, `frontend/Init.cpp` (full),
  `ps5/tests/{mock_platform.cpp, fiber_test.cpp, mapper_test.cpp, clock_test.cpp}`, `check-init-drift.py`.
- **Dependencies:** M1.
- **Risks:** R03 (placement), R04 (fiber), R10 (clock).
- **Acceptance:**
  - Host tests pass.
  - On the console, the boot log shows:
    - 4 GiB guest + 512 MiB jump-table reservations placed outside the GPU windows;
    - MEM1/MEM2 committed;
    - the fiber context switch self-test passed (10⁶ switches, MXCSR preserved);
    - TSC frequency and clock check;
    - the title list scanned from `games/`;
    - bytes written this session.
  - A second start writes ≤ 64 KiB (logs only when asked).
- **Commands:** `ps5/tests/run-host-tests.sh`; `ps5/tools/run.sh --setting testing.selftest=platform --until 'selftest: end'`
  (TESTING.md §5.1a).

## M3 — Vulkan / RADV (BUILT 2026-12-21; host tests pass; console acceptance not run)

- **Status (2026-12-21).** Everything below is implemented and builds; the title links with the RADV
  release archive of PS5 Mesa `1b4286c66ca0` and `ps5/tests/run-host-tests.sh` passes. Not run on a console,
  so the console acceptance is open (TESTING.md §5.2). Built: `vulkan/{Display, RadvEnv, RendererAccess,
  CapabilityDump}.*`, `frontend/{LauncherDisplay, WindowSystemPS5}.*`, `ps5/tools/build-radv.sh`, the
  `PS5:` hunks in `VulkanAPI.{h,cpp}`, `VulkanRenderer.{h,cpp}`, `SwapchainInfoVk.cpp`, `helpers.cpp`,
  `imgui_impl_vulkan.{h,cpp}`, and Dear ImGui 1.89.5 → v1.93.1 for every target.

- **Deliverables:**
  - RADV built from PS5 Mesa's nightly line: `cemu-ps5-nightly` at `1b4286c66ca0`, the newest Mesa main
    (`a9441627c9a2`, 2026-12-21) merged into the PS5 tree. The series is `ps5/patches/PS5_Mesa` (24 patches on
    BASE, `EXPECTED_TREE` `ced7f0a8adf6`) and `ps5/patches/PS5_Vulkan` (10, `ab13df26f2d3`);
    `ps5/tools/build-radv.sh` checks that `git am` on BASE gives those trees and the pins in `deps.lock`
    have them, and `release` builds the archive through PS5_Vulkan (`tools/build-radv.sh release`);
  - ICD loader branch (`vk_icdGetInstanceProcAddr(NULL, …)`; no dlopen in Cemu's code);
  - `VK_KHR_display` surface (2160p, 1440p, 1080p at 59.94 Hz, or 119.88 Hz with Graphics › Refresh Rate at
    120 Hz; FIFO; a mode change makes a new surface);
  - `VulkanRenderer` constructed by the frontend, one at a time (ARCHITECTURE §4.6);
  - capability dump (Debug › Capability Dump → `capabilities.txt`);
  - the launcher presented on `VulkanRenderer` at the display's rate, pads live (PadHubPS5);
  - `MESA_SHADER_CACHE_DIR` (`/data/cemu/cache/radv`) + egid; TMPDIR;
  - compile-thread caps (`GetPhysicalCoreCount` → 4: pipelines 3, shaders 2);
  - driver pipeline-cache policy hook (`CemuPS5_DriverPipelineCacheFile`: not kept, RADV's cache holds the
    shaders);
  - Graphics › Display Resolution; the boot log's display lines (mode, frame-interval spread every 600
    frames, memory every 60 s); the self-test's display checks.
- **Modify:** `VulkanAPI.{h,cpp}`, `VulkanRenderer.{h,cpp}`, `SwapchainInfoVk.cpp`, `helpers.cpp`,
  `imgui_impl_vulkan.{h,cpp}`, `imgui_extension.cpp`, `dependencies/imgui`; SSimco `03e1aab3` if the dump shows
  a missing feature.
- **Create:** `vulkan/*`, `frontend/LauncherDisplay.*`, `ps5/tools/build-radv.sh`.
- **Dependencies:** M1 (M2 for the frontend paths).
- **Risks:** R01 (cold-cache hang), R02 (missing extension), R05 (surface recreate).
- **Acceptance:**
  - `capabilities.txt` lists every item of FEASIBILITY §3.1.
  - Each forced feature is present, or a decision is recorded.
  - The UI renders at 2160p and 1080p at 59.94 Hz, and at 119.88 Hz on a TV that takes it, with FIFO pacing
    measured against the actual rate (frame interval spread in the log).
  - 30 minutes in the UI with no growth in direct memory.
  - Clean exit.
- **Commands:** `ps5/tools/build-radv.sh` (check) and `ps5/tools/build-radv.sh release`;
  `ps5/tools/run.sh --setting testing.capability_dump=1 --fetch capabilities.txt`;
  `ps5/tools/run.sh --setting testing.selftest=platform --until 'selftest: display end'`;
  `ps5/tools/run.sh --setting testing.display=1080p --setting testing.screenshot=1 --fetch cemu-screenshot.png`;
  `ps5/tools/run.sh --setting testing.seconds=1800 --timeout 2000` (TESTING.md §5.2).

## M4a — PPC execution on the interpreter (BUILT 2026-12-21; PC results recorded; console acceptance not run)

- **Status (2026-12-21).** The test program is `ps5/tests/guest/` (C on wut, built by `build.sh` with
  devkitPPC r51 and wut v1.9.2 from `/opt`, pinned in `deps.lock`; never packaged). PC Cemu at the pin
  runs it through the headless driver `ps5/tests/guest/host` (`pc-core` preset): 25 checks, 0 failed,
  checksum `830e6fe893cae4df`, 87 results identical in all three CPU modes, clock drift under 10 ppm over
  10 s; the interpreter's results are `ps5/tests/guest/expected/pc-interpreter.txt`. On the console the
  title runs the program headless before the launcher with Debug › CPU Test Program (or
  `testing.cpu_test=1`), through Cemu's own standalone-RPX path (`CafeSystem::PrepareForegroundTitleFromStandaloneRPX`,
  `frontend/GuestRun`), and writes the results and a PASSED/FAILED line to the boot log; built only. Play
  from the launcher is not wired: that is M6's. Found on the way: Cemu's main-core idle loop never sees
  `OSSchedulerEnd` when no guest thread is left (a hang at the program's exit); fixed in
  `coreinit_Thread.cpp` behind `PS5:`. A new fiber now starts with the guest cores' MXCSR, not its
  creator's.

- **Deliverables:** guest code runs. A homebrew RPX (open-source test program, built by me, not shipped)
  reaches its main loop. Guest threads switch. Timers fire at the right rate.
- **Modify:** none beyond M2.
- **Create:** `ps5/tests/guest/` (homebrew test RPX sources and expected output, including a denormal and
  rounding probe).
- **Risks:** R04, R10.
- **Acceptance:**
  - The homebrew test prints its expected checksums, matching PC Cemu (interpreter).
  - FP probe results match PC Cemu bit for bit.
  - The emulated clock drifts less than 0.1% from the console clock over 10 minutes.

## M4b — JIT (BUILT 2026-12-21; PC results identical to stock; console acceptance not run)

- **Status (2026-12-21).** Built: `cpu/AbiThunks.*` (thunks made per call target on demand, 64 KiB
  executable chunks from MemMapper), the two `BackendX64.cpp` call sites and the SysV entry prologue
  (`PS5:`), the jump table in the guest mapper's reserve, core threads placed on processors 0–1, 2–3, 4–5
  (`cpu/JitState`), the recompiler dump off, CPU › Mode (Cemu's `cpu_mode`, Auto by default) and the
  boot log's `jit:` lines (thunks, exec bytes, jump-table commit, each core's processors and MXCSR).
  `ps5/tests/thunk_test.cpp` passes (395 checks). The `pc-ps5abi` preset (Cemu's core with the PS5's
  thunks and prologue on the PC) runs the test program with results identical to stock in Single-core
  interpreter, Single-core recompiler and Multi-core recompiler (3 thunks, 54 lookups). A commercial title on
  the PC and every console step are the owner's (TESTING.md §5.3). No CI job: the repository's workflows
  are upstream's.

- **Deliverables:**
  - SysV entry prologue;
  - on-demand thunks;
  - exec memory through `MemMapperPS5`;
  - jump table in direct memory;
  - thread placement for core threads;
  - recompiler dump off.
- **Modify:** `BackendX64.cpp` (two emitter sites + prologue), `precompiled.h` (already done).
- **Create:** `cpu/AbiThunks.*`, `ps5/tests/thunk_test.cpp`, `pc-ps5abi` preset in CI.
- **Risks:** R06 (ABI), R07 (code cache growth).
- **Acceptance:**
  - `pc-ps5abi` boots the homebrew RPX and one commercial title on the PC with results identical to stock.
  - On the console, the homebrew test passes in single-core and multi-core recompiler modes.
  - The boot log shows the thunk count, exec bytes and the jump-table commit.
  - 30-minute soak with no crash.

## M5 — Basic Wii U system emulation (BUILT 2026-12-21; PC results recorded; console acceptance not run)

- **Status (2026-12-21).** Built: the boot log's `system:` block (IOSU, `mlc01` found or created, the
  accounts and the active one, the shared fonts' source, keys.txt, `online: off`), as `PS5:` hunks: sockets without
  SIGPIPE, the reason a title is not listed, a keys.txt that is never emptied, `Code`/`Content`/`Meta` in any case; the `fsc` mount observer, write-if-changed for `persisid.dat` and the
  saves' meta files, Debug › Title Mount Test (`frontend/TitleTest`, `testing.title_test=1`), the
  launcher's Library › Saves, Settings › Account and Game Information › Contents, and Cemu's own shared
  fonts (Noto, OFL-1.1) in the package. The test titles are made by `ps5/tests/titles/make-test-titles.py`
  (the guest test program in every format, made-up IDs and keys; never committed or packaged) and checked
  by `run-title-test.py`, part of `run-host-tests.sh`. On the PC: 6 of 6 formats mount and run to their exit
  with base, update, DLC and save checked; a second run writes none of the 16 files Cemu keeps; an
  unreadable keys.txt is left as it is. Every console step is the owner's (TESTING.md §5.5a).

- **Deliverables:**
  - IOSU/FSA/ACT/MCP start;
  - MLC creation;
  - default account;
  - fonts;
  - all title formats mount (extracted, WUA, WUD/WUX + keys, NUS);
  - updates/DLC mount;
  - saves;
  - keys.txt never emptied; sockets without SIGPIPE;
  - title-list cache write-if-changed.
- **Modify:** `KeyCache.cpp`, `nsysnet.cpp`, `TitleList.cpp` (if needed).
- **Acceptance:**
  - Each format's test title reaches `LaunchForegroundTitle` with all mounts logged.
  - The save list is shown.
  - No keys file is ever rewritten empty (test with an unreadable file).
  - Online stays off.

## M6 — First game boot (BUILT 2026-12-21; PC results recorded; console acceptance not run)

- **Status (2026-12-21).** Built: Play starts the game from the launcher (`frontend/GameSession`): the
  launcher's renderer is shut down, Cemu's `PrepareForegroundTitle`, a new `VulkanRenderer` on the same
  display, `LaunchForegroundTitle`, with `game:` lines in the boot log; the In-Game Menu (Resume, Return to
  Library) drawn in Cemu's overlay pass; Return to Library and the next game in the same process (RISKS R14:
  decided in-process); 120 Hz holds each picture two refreshes (`SetGuestPacing`); Cemu's defaults
  (asynchronous shader compile) unchanged; an error on the GPU thread stops the game, not the process, and
  brings the launcher back with a message; fence waits in slices with the boot log written out at 10 s.
  Copies and readbacks are kept inside their images, a stored fetch shader Cemu cannot read is left out, and
  descriptor pools are added as they are needed. Test titles: the graphics test program
  (`ps5/tests/guest/gfx`, a 2D and a 3D scene) with the reference pictures `ps5/tests/guest/expected/gfx-2d.png`
  and `gfx-3d.png`; on the PC both presets give them pixel for pixel, three games in one process and a
  GPU-thread error recovered (TESTING §2.3). Debug › Graphics Test Program runs it on the console. Not done
  here: a commercial game's boot (the owner's, TESTING §5.7), and every console step (TESTING §5.8a). The
  game gets no controller before M7 (M7 gives it one).

- **Deliverables:**
  - a 2D and a 3D test title boot to gameplay on the interpreter (then the JIT when M4b passes);
  - frontend ↔ LatteThread ownership handover;
  - no copy, readback or stored shader that can make the GPU fault;
- **Risks:** R01, R08 (GPU fault hangs the console), R11.
- **Acceptance:**
  - Cold-cache first boot completes without a hang, the first time, with an empty RADV cache.
  - The picture matches a PC Cemu screenshot of the same scene (TESTING §5.8).
  - Exit to the library and a second game in the same process, or a recorded decision to relaunch
    (RISKS R14).

## M7 — Audio and controller (BUILT 2026-12-21; PC results recorded; console acceptance not run)

- **Status (2026-12-21).** Built, and tested only on the PC; I have not run any of it on the console.
  - Audio: `PS5AudioAPI` (`src/audio`, `IAudioAPI::PS5AudioOut`) plays Cemu's TV and GamePad sound with
    Cemu's own settings (Latency; Device, Channels and Volume for each). The TV's sound goes to the
    console's output and the GamePad's to the device chosen for it, which Cemu leaves Disabled by
    default. The devices are "Default Device" and "DualSense Speaker". The ring is
    `platform/ps5/audio/AudioStream`: it starts at Cemu's latency, trims back to it when the audio clock
    runs slower than the guest (A/V sync), plays silence while paused, and counts underruns for the
    boot log. Settings has a new Audio category with Cemu's audio rows; the rows are Cemu's own
    `config.xml` values.
  - Input: `PS5PadController` (`src/input/api/PS5Pad`, `InputAPI::PS5Pad`) gives Cemu's input system:
    - the DualSense's buttons, sticks and triggers;
    - its motion, through Cemu's motion handler as an SDL controller gives it;
    - its touch pad as the GamePad's touch screen;
    - its rumble at Cemu's Rumble setting;
    - its light bar, in the player's colour.
    A game starts with a Wii U GamePad on player 1's DualSense and a Pro Controller for each other
    DualSense, on Cemu's default mapping, unless the player has set them up. Settings › Controls ›
    Input settings has Cemu's Input settings for players 1–4: Emulated controller, Controller, Rumble,
    Use motion, each mapping, and Default Mapping, with Cemu's labels. The profiles are Cemu's
    `controllerProfiles/controllerN.xml`.
  - Pause: the In-Game Menu (Options, or the PS button's menu over the game) pauses the title. The
    cores stop at a gate, guest time stops, the audio plays silence, and the last picture is redrawn.
    Resume carries on from the same sample and the same tick. This closes RISKS R34.
  - Hold Options: a short press of Options is the GamePad's + button. The menu's second entry shows the
    GamePad's screen on the TV.
  - The Wii U software keyboard: while a game shows it, my on-screen keyboard types into it with the
    pad.
  - 120 Hz pacing is unchanged.
  - Mesa main 9232a22c366f is merged into the driver.
  - PC tests (TESTING §2.4): the audio ring, the pad's mapping and units, the touch mapping (worst
    0.03%, within 2%), Cemu's profile round trip, the pause in the CPU (87/87) and graphics (0 differing
    pixels) tests, and the screens' previews.
  - Not done here: every console step (TESTING §5.9).
- **Owner decisions:** OPEN-QUESTIONS (motion off and rumble 0% by default, as Cemu; the controller
  type of a player set to Disabled).

- **Deliverables:**
  - `PS5AudioAPI` (TV + GamePad sound policy);
  - `PS5PadController` (buttons, sticks, gyro, touch, rumble, light bar);
  - default profiles;
  - controller remap UI;
  - quick menu on PS (pause/resume, SSimco `9f72963d`);
  - on-screen keyboard (`e43871fa`).
- **Modify:** `IAudioAPI.*`, `InputAPI.h`, `ControllerFactory.cpp`, `InputManager.cpp`, the audio and input
  CMake files, `CafeSystem.*`, `swkbd.*`.
- **Acceptance:**
  - No audio underruns in a 30-minute session.
  - A/V sync within one video frame in a cutscene.
  - Gyro direction and scale match a PC DualSense over SDL.
  - Touch lands within 2% of the intended GamePad coordinate.
  - Rumble works.
  - Pause and resume do not desynchronise audio.

## M8 — GamePad display (BUILT 2026-12-22; PC results recorded; console acceptance not run)

Built (PC-tested; see HISTORY and FRONTEND): the GamePad's screen on the TV keeps its last picture (the
black screen a console run showed), with `screen:` boot-log lines; the In-Game Menu laid out as Crux2's
quick menu with More chosen and ordered (Edit game profile, Overlay, Audio, Controls, Save Boot Log,
Capture Frame, Restart Game; Phone GamePad and Community Patches as tiles); Cemu's graphic packs from the data folder and Graphic
Pack Folders, a game's Graphic Packs page, the community download, 120 Hz pacing for 60 FPS packs and the
render size in the boot log. The console steps are TESTING §5.16. On 2026-12-22 the composite layouts and the
touch cursor followed (Settings › Graphics › Screen Layout, console steps §5.28), so every deliverable is built.

- **Deliverables:**
  - default swap behaviour mapped to controls;
  - opt-in composite layouts (side by side, stacked, PiP);
  - touch cursor overlay;
  - per-title start-with-GamePad respected.
- **Modify:** `LatteRenderTarget.cpp`.
- **Create:** `vulkan/ScreenLayout.h`, host test of the layout maths.
- **Acceptance:**
  - Each layout is correct at 1080p and 2160p.
  - A GamePad-primary title is playable.
  - Touch matches the drawn GamePad in every layout.
  - Acquire-wait statistics are unchanged against swap mode within run-to-run spread.

## M9 — Performance

- **Deliverables:**
  - a measured baseline (TESTING §6; the measurement is built, the console runs are §5.30);
  - then one change at a time, each kept only if its gain exceeds run-to-run spread (PSGopher
    `docs/dev/performance.md` rules).
- **Candidates:**
  - thread layout;
  - compile pool sizes. First: the threads that compile the stored pipelines before the game starts, 4 here and up to 8
    in Cemu. The Wii U's cores do not run yet, and a downloaded cache can hold 54,145 pipelines;
  - the scheduler lock, the idle cores and the submit thread (built 2026-12-25, HISTORY; the console's figures are still to come);
  - swapchain depth 5 + `wsi_videoout_set_queue_depth`;
  - Cemu's VSync "Match emulated display" (cemu.cfw.guide recommends it);
  - `RADV_THREADED_RECORDING` (done, on: 4 % less of the GPU thread's time a picture on the PC, HISTORY 2026-12-24);
  - fast-then-optimise pipelines;
  - guest-memory import (Cemu-nx);
  - LTO (on) and PGO (Crux2 pipeline);
  - exec chunk size.
- **Rule:** every candidate keeps accuracy. A candidate that trades accuracy ships only as a named opt-in
  setting.
- **Acceptance:**
  - Results are recorded with method and spread.
  - Defaults are changed only with the measurement behind them.
  - Full speed is held during shader compilation with a cold cache (async compile on, skipped-draw count
    logged), never by shipping a warm cache.

## Save states (planned 2026-12-27; built 2026-12-29; PC-tested; console acceptance not run)

Saving a game at any moment and going on from there, which Cemu cannot do. What stands in the way, and what I take from RPCS3, OGBox, Crux2 and PSFlyCast, is in
[research/08-save-states.md](research/08-save-states.md), with the four stages this follows and the limits that stay.

- **Stage 1 (done on the PC):** threads, memory, clocks and modules. A test program is saved on the PC and goes on in a new process, in both CPU modes.
- **Stage 2 (done on the PC):** files, sound, controllers, the system's libraries, the GPU's registers and queue. The graphics program goes on in a new process with the same picture.
- **Stage 3 (done on the PC):** the pictures only the GPU has, bit for bit, at the resolution they were drawn in.
- **Stage 4 (done on the PC):** six slots for each game in the In-Game Menu, with a picture and the time. Open: the console (TESTING 5.76).
- **After it (done on the PC):** states share what they have in common; one made with other Community Patches starts the game again with them; a game can be started from a state. Open: the console (TESTING 5.77).
- **Rule:** a state that would be incomplete is refused, with the reason. A game's own save is never touched by it.

## Saves (BUILT 2026-12-27; host tests pass; console acceptance not run)

- **Built:** copy, export, import and delete of each account's save (FRONTEND, Library › Saves; TESTING 5.72).
- **Not built:** all games' saves in one file, and a copy made by itself before a save is replaced.

## M10 — Compatibility and release preparation

- **Deliverables:**
  - compatibility run of the test list (TESTING §8) with results;
  - in-process multi-title lifetime (libretro `f6388d6e`, `ee143fcc` adapted) or the documented relaunch
    decision;
  - notices and `LEGAL.txt`;
  - README release notes (Added/Changed/Fixed);
  - `contentVersion` bump;
  - one ZIP + `SHA256SUMS`;
  - the `ps5-release` checklist.
- **Acceptance:**
  - Regression battery green.
  - Ten consecutive boot→quit→boot cycles in one process with direct memory back to baseline ±64 MiB.
  - Owner approval of the release (`ps5-release` skill).
