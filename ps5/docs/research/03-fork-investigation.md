# 03 – Cemu fork investigation (for a native PS5 port)

Date of investigation: 2026-12-20. Method: git only. All six repos were fetched as remotes into
`/home/user/cemu-research/Cemu` (remotes `nx`, `libretro`, `ssimco`, `melted`, `ext`, `gp`).
`gh api repos/<owner>/<repo>` was **denied for every repo** ("GitHub access … not enabled for this session", HTTP 403),
so stars, licence metadata, PR/issue state, release pages, "archived" flags and *unmerged upstream PRs* are **unverified**.
Everything below comes from commit history, trees and diffs. Hashes are 8-char abbreviations; `ref:path` means a path at that fork ref.

Upstream baseline: `origin/main` = `2a7f632d` (2026-12-17), latest tag `v2.6`. Upstream's branch is `main`, not `master`.

Legend: **[V]** verified from git, **[I]** inference from code, **[U]** unverified / needs hardware or network check.

---

## 0. Upstream facts relevant to a PS5 port (checked in the local clone)

| Fact | Evidence |
|---|---|
| wx is already isolated from core code behind a single header `src/gui/interface/WindowSystem.h`; GUI is a separate CMake lib `CemuGui` and `ENABLE_WXWIDGETS` gates `add_subdirectory(wxgui)` (option text still says "Currently required"). | `67de63be` (SSimco, 2025-07-15, #1633); `src/gui/CMakeLists.txt`; `CMakeLists.txt:150` **[V]** |
| `main.cpp` only calls `WindowSystem::Create()`; a new platform supplies its own implementation of the WindowSystem functions (see the Android/libretro/Switch examples below). | `src/main.cpp:238-273` **[V]** |
| FreeBSD/BSD build support exists upstream (execinfo, SPIRV-Tools link, `sysctl hw.physmem`, `bswap*` macros, BUILD.md section). | `4efa40c5` (2025-07-23, #1632) **[V]** |
| SDL is optional upstream. | `8e3e961b` (SSimco, 2026-05-09, #1895) **[V]** |
| AArch64 PPC recompiler backend is upstream (irrelevant for x86-64 PS5). | `081ebead` (#1556), `3a1d2573` (#2027) **[V]** |
| A Metal renderer exists upstream (3rd backend; proves Renderer abstraction is real, and Metal-only code is already `#if`-excluded on non-Apple). | `26e40a4b` (2025-12-06, #1287), `a20032ff` **[V]** |
| Single-display GamePad is **already supported upstream**: with no pad window, `LatteRenderTarget.cpp:1020-1045` shows the DRC picture on the main backbuffer when TAB is held (`WindowSystem::IsKeyDown(TAB)`), or when a VPAD "screen active"/"toggle" binding is pressed (`controller->is_screen_active()` / `is_screen_active_toggle()`); `LatteGPUState.isDRCPrimary` toggles. A PS5 port can map a pad button to this with zero renderer change. | `src/Cafe/HW/Latte/Core/LatteRenderTarget.cpp:1020-1045` **[V]** |
| x64 recompiler allocates code as one RWX block via `MemMapper::AllocateMemory(..., P_RWX)` and a large reserved direct jump table (`ppcRecompilerDirectJumpTable`), committed in blocks. Both need re-checking against PS5 memory/W^X rules. | `src/Cafe/HW/Espresso/Recompiler/BackendX64/BackendX64.cpp:1353`, `PPCRecompiler.cpp:518,687` **[V]**; PS5 behaviour **[U]** |
| Guest memory is anonymous `mmap` reservations. | `src/util/MemMapper/MemMapperUnix.cpp:35,58` **[V]** |
| Upstream search for Android / libretro / "headless" / GUI-abstraction work in `git log`: only #1633 (wx isolation), #1895 (optional SDL), #1632 (BSD). No Android, libretro or console port merged. Open upstream PRs cannot be listed (API denied) **[U]**. | `git log origin/main --grep` **[V]** |

---

## 1. NaGaa95/Cemu-nx  (Nintendo Switch / Switch 2)

**(a) Reachable:** yes (`git ls-remote`).
**(b) Branches:** `main` only (default). Tip `b8c55be8` "Bump version to 1.3.6", **2026-12-17**. Version bumps 1.0→1.3.6 between 2026-07-19 and 2026-12-17.
Cadence: 147 own commits since 2026-04-26; 78 in last 90 days, 38 in last 30 days. **Very active.** Essentially one maintainer ("naga") plus cherry-picked contributors **[V]**.
**(c) Base:** merge-base with upstream = `2a7f632d` (2026-12-17) → **0 behind, 147 ahead**. They merge upstream continuously ("Merge latest official Cemu": `cb6f047a`, `581c6f31`, `6cb455c7`, `c5905b38`, `a89011c5`, `42b613fb`, …). Best-synchronised fork of the six.
**(d) What it really contains** (diff vs upstream: 653 files, +91k/−1.4k; the bulk is additive):

| Area | What it does | Where |
|---|---|---|
| Platform layer (replaces wx; no window system) | `WindowSystemSwitch.cpp` implements upstream's `WindowSystem.h` and also contains the **headless startup sequence** (`CommonInit`: `AES128_init`, `PPCTimer_init`, `ActiveSettings::Init`, config load, `LatteOverlay_init`, `IAudioAPI::InitializeStatic`, `GraphicPack2::LoadAll`, `InputManager::instance().load()`, `CafeSystem::Initialize`, `CafeTitleList::Initialize`, `CafeSaveList::Initialize`; matching `CommonShutdown`). Best reference for a PS5 `main`. | `nx/main:src/platform/switch/WindowSystemSwitch.cpp` (~L533–700, L825–900 title launch via `CafeSystem::PrepareForegroundTitle` / `…FromStandaloneRPX` / `LaunchForegroundTitle`), `main_switch.cpp`, `SwitchStartup.cpp` |
| Build | CMake branch `PLATFORM_SWITCH`: separate `CemuBin` source list (no `main.cpp`), devkitPro deps instead of vcpkg, `--wrap=argvSetup`, LTO, romfs generation, NRO packaging. wx not built. Needed `switch_stubs.cpp` (sysconf, pipe, pthread_sigmask, posix_memalign stubs) — the list of POSIX gaps a console libc has. | `CMakeLists.txt`, `src/CMakeLists.txt`, `cmake/switch/*.cmake`, `src/platform/switch/switch_stubs.cpp`, `common/SwitchPosixCompat.cpp` |
| UI/frontend | Two-binary design: separate controller-driven **launcher NRO** (SDL2/SDL_image, tinyxml2; library, install from file manager, settings, shader-pack download, SMB shares) writes a `switch.ini` "handoff" file read by the core at boot (`LoadHandoff`/`Handoff()`); in-game quick menu is ImGui (`SwitchOverlay.cpp`). Launcher is a ~8.6k-line `main.cpp` monolith — works but not clean. | `nx/main:switch_launcher/source/main.cpp`, `…/ui_kit.cpp`, `src/platform/switch/SwitchOverlay.cpp` |
| GamePad on single display | `SwitchGamePadLayout {Disabled, PadOnly, Right, Left, Below, Above}`; composite layouts present TV+DRC into one surface; `pad_open` in `WindowInfo` is driven from layout; pad swapchain separate (`m_padSwapchainInfo`, `DestroyPadSurface`). On Switch 2 also "GamePad on a second window" for external display (`3beae76f`). | `WindowSystemSwitch.cpp` L75–245, `SwitchOverlay.cpp` L260–285, `VulkanRenderer.cpp` diff (`IsPadWindowActive`, `DestroyPadSurface`); `3beae76f` |
| Touch / motion | `SwitchGamepadController` derives from upstream `ControllerBase` (`has_motion`, `get_motion_sample`); touch via `hidInitializeTouchScreen`; Joy-Con "mouse" pointer acts as GamePad touch (`SwitchInput.cpp`), MotionPlus/Wiimote emulation added to `WPADController`/`WiimoteController` (`66580e50`, `9949031e`, `68c193d1`). DSU client disabled (`6069396f`). | `src/platform/switch/SwitchInput.cpp`, `src/input/emulated/WPADController.cpp` |
| Audio | Two `IAudioAPI` backends: libnx `audout` (`SwitchAudioAPI.cpp`) and `audren` renderer (`AudrenAPI.cpp`; `65ceb08f`), mic as GamePad mic (`58895ccc`). Pattern = new class behind upstream `IAudioAPI`/`IAudioInputAPI`. | `src/audio/AudrenAPI.*`, `src/platform/switch/SwitchAudioAPI.cpp` |
| Vulkan on a no-window-system console | `VK_NN_vi_surface` instance ext + `CreateViSurface`; applet suspend handling (`HandleSwitchAppletSuspension`); pipeline-cache memory budgets; `VulkanQuery`/`SwapchainInfoVk` tweaks. Vulkan driver is bundled Mesa NVK ("SwitchVulkanDriver"). | `VulkanRenderer.cpp`, `VulkanAPI.cpp`, `cmake/switch/SwitchDependencies.cmake` |
| **Guest-memory import + snapshot cache (perf)** | `vk_host_memory_import` forced on (`MemMapper::SetGuestMemoryImportRequired`), GPU reads imported guest memory; `VKRGuestBufferCache.{h,cpp}` (new, ~200 lines, page-generation snapshot cache with HOST_VISIBLE|HOST_CACHED buffer); `e859511e` removes needless GPU waits so only **streamout** copies stall draws (cites TheAJLive's *Cemu-NX2* `dcfa572f` as source — another fork not in my list **[U]**). Directly relevant to PS5's unified memory **[I]**; RADV/PS5 support for `VK_EXT_external_memory_host` **[U]**. | `src/Cafe/HW/Latte/Renderer/Vulkan/VKRGuestBufferCache.cpp`, `VulkanRendererCore.cpp` (`PrepareGuestDraw`), `VKRMemoryManager.cpp` (texture eviction groups, merged `vkFlushMappedMemoryRanges`), `6bea7614`, `e859511e` |
| **JIT W^X abstraction (aarch64 on Switch, but the pattern is portable)** | `SwitchJit.{h,cpp}`: dual-mapped RW/RX arenas (`SwitchJit_AllocRw/RwToRx/FlushCode`); `PPCRecompiler` gains `GetJumpTableEntry/SetJumpTableEntry/EnsureWritableJumpTableEntry` so the 4-GiB-class direct jump table becomes a small directory with lazily committed pages (`static_assert(sizeof(PPCRecompilerInstanceData_t) <= 0x1000)`), retired-function list kept executable until all cores stop, worker-wake condvar. Only the AArch64 backend is edited (`BackendAArch64.cpp` +460); **no x64 backend changes** **[V]** (`git diff … BackendX64` empty). | `src/platform/switch/SwitchJit.cpp`, `PPCRecompiler.cpp/.h`, `47f632e6`, `fcae0752`, `fa286afe` |
| Memory | Own guest address-space manager (`SwitchGuestMemory*`, `MemMapperSwitch.cpp`, `svcMapMemory` import of MEM2 `daa74aba`, 39-bit AS requirement `db80bad5`), memory budget (`SwitchMemoryBudget`), dlmalloc replacing newlib malloc (`f44fc60d`). Mostly Horizon-specific. | `src/util/MemMapper/*Switch*`, `src/platform/switch/SwitchMemory*.cpp` |
| Other renderer | **Deko3D** backend (56 files, ~10k lines, `src/Cafe/HW/Latte/Renderer/Deko3D/*`) – NVIDIA-only, irrelevant. | `6bea7614` |
| Post-processing / frame gen | LSFG (needs proprietary Lossless Scaling DLL at runtime), MAKO scaler/SMAA ported from ARMSX2-nx. | `third_party/lsfg-vk`, `third_party/lsfg-deko3d`, `src/Cafe/HW/Latte/Renderer/MakoShaders.h`, `VKMakoPost.cpp`, `d893652d` |
| Generic emulation fixes (portable, mostly small) | see §8 list | various |

**(e) Advertised vs actual.** README is upstream's with one paragraph ("runs Cemu on Switch and Switch 2 … `cemu.nro` / `cemu-nx2.nro`"). Everything else is in code. Code is clearly functional/long-lived (versioned releases, PGO profiles `95f7d8b4`, shader packs). No `CLAUDE.md`/`AGENTS.md`, no AI co-author trailers **[V]**.
**Licence/suitability flags:**
- `third_party/lsfg-vk` is **GPL-3.0** (`LICENSE.md`), `MakoShaders.h` header says `GPL-3.0-or-later AND MIT`; added `LICENSE.GPLv3.txt` at the root. Mixing into an MPL-2.0 tree is a licence problem for any redistributed binary → **exclude** LSFG/Mako/lsfg-deko3d **[V]**.
- Deko3D, libnx/libounce/kaiHEN/SaltyNX/GameShare/amiibo-via-Switch/SMB/libusbhsfs code: console-specific, irrelevant.
- aarch64-only backend edits: irrelevant for x86-64.
- Launcher monolith and heavy `#if defined(__SWITCH__)` sprinkling inside Vulkan/Latte core files make wholesale merges noisy; port by **pattern**, not by diff.
**Verdict:** Best *reference implementation* of a console port of Cemu (headless entry, no wx, Vulkan without desktop WSI, controller-only UI, single-display GamePad composite, guest-memory import). Not a base for PS5 (Horizon-specific, aarch64-only JIT work).

---

## 2. WizzardSK/cemu-libretro

**(a) Reachable:** yes.
**(b) Branches:** `libretro` (default per README / buildbot), `pr45-test` (tip `1f9f575c` 2026-12-16; +1 commit vs `libretro`: Amiibo tap, `TryTheSauceBoss`), `switch2` (tip `b1646088` 2026-12-20; 24 commits on 2026-12-20 alone: "Switch 2 probe build", experimental, builds a libretro core as `.nro` via libounce; its own commit says MemMapper "refuses (to be ported from Cemu-NX2)"). `libretro` tip `fb16de3f` 2026-12-18 (bot translation commit); last human commit `e901dc58` 2026-12-16.
Cadence: 475 commits ahead of base; 184 in last 90 days (449 by WizzardSK, 12 bot, 10 "Chris"/sunlollyking, others). Active but main branch is slowing (4 in last 30 days) vs `switch2` burst **[V]**.
**(c) Base:** merge-base `b487cb70` (2026-11-10) → **27 behind, 475 ahead**. Upstream merged manually every ~2–3 weeks (`1179136a`, `91df0116`); `.upstream-excluded` file keeps removed wx/SDL/cubeb files from returning on merge (README) **[V]**.
**(d) Content** (diff: 552 files, +49k/−73k; mostly deletions of GUI/input/audio backends):
- **wx removal = deletion**: `src/gui/wxgui` removed (~32k lines), standalone input backends (SDL, DSU, XInput, DirectInput, hidapi/BlueZ keyboard) and audio backends (cubeb, XAudio2, DirectSound) removed; `ENABLE_LIBRETRO` forced ON in `CMakeLists.txt` ("This repository builds the libretro core and nothing else"). `src/libretro/LibretroWindowSystem.cpp` (114 lines) is a stub `WindowSystem` (Create no-op, errors logged, `IsPadWindowOpen()` returns false) — same seam as Android/Switch. Result: **it is no longer a desktop-capable Cemu**; breaking upstream compatibility by design.
- **Frontend interface** = libretro API: `src/libretro/CemuLibretro.cpp` (~6.7k lines, one file: `retro_*` exports, GL/Vulkan context negotiation, input, video, options, title manager, account rename, WUA conversion), `libretro_core_options.h` (+ 40k-line generated translations), `LibretroAudioAPI.cpp` (lock-free ring buffer behind `IAudioAPI`), `input/api/Libretro/*` (controller provider), `LibretroGraphicPacks.cpp` (graphic packs embedded in the binary), `Common/VFSFileStream.cpp`.
- **GamePad on single display**: `LibretroDRC.h` – `LibretroScreenLayout {Tv, GamePad, SideBySide, TopBottom, PictureInPicture}` with `LibretroDRC_ComputeViewport`; Vulkan renderer composites TV+DRC into one output image (`VulkanRenderer.cpp:~1371` "Libretro has no pad-window swapchain; we composite TV+DRC into the single …"). Touch = mouse/touchscreen mapped to GamePad area, software cursor `DrawLibretroCursor` (`1c675489`). Motion from frontend sensors (`GamePad Motion` option). Rumble forwarded. All via `VPAD`/`padscore` hooks (`vpad.cpp +214`).
- **Vulkan without a window system / swapchain**: renders on the **frontend's** VkDevice/queue (`RETRO_HW_CONTEXT_VULKAN`), no swapchain; frame handed over via `retro_hw_render_interface_vulkan`; queue access serialized with `LibretroVkQueue::Lock` (frontend queue lock); device extension/feature negotiation list (`g_libretroVkDeviceExtensions`, `g_libretroVkHas*`) so renderer uses only enabled features; `libretro_frame_gate_wait()`. Async-compile descriptor-set bug fix `6800dbe3`. Mobile-driver workaround `g_libretroNarrowBC1`. Relevant idea for PS5: *feature gating from what was actually enabled*; most of the rest is libretro-specific.
- **JIT**: x64 backend touched only slightly (17 lines): leave-recompiler path fix and `PPCRecompilerX86_freeExecutableMemory()` to free RWX blocks on core unload; env `CEMU_LIBRETRO_FORCE_INTERPRETER`; crash-log helper `PPCRecompiler_lookupTableFaultInfo` for faults in the jump table (`PPCRecompiler.cpp`). Android path uses `xbyak_aarch64` (aarch64 irrelevant).
- **Fibers**: Boost.Context fcontext fiber for Android/Switch2 (`src/util/Fiber/FiberAndroid.cpp`, +206).
- **Audio timing**: AX pacing options ("ax-even-pacing" `8f13bc46`, audio thread `c20930cb`).
- **Lifecycle**: "keep loaded" fixes so the emulator can run several titles per process (`f6388d6e` free guest memory on unload, `ee143fcc`, `1179136a` lifetime-bound static data) — useful if the PS5 app should return to a launcher without restarting the process.
- **Save states**: none (`retro_serialize_size` returns 0) — README-confirmed.
**(e) Advertised vs actual:** README (dated 2026-10-23 status) is detailed and matches the tree (core options, layouts, graphic pack embedding). Maintainers use AI assistance openly (`CLAUDE.md`, `AGENTS.md` at root; `c20930cb` has `Co-Authored-By: Claude Opus 5.5`) **[V]**. 6.7k-line single file and very long, narrative commit messages. Stale comment: `LibretroDRC.h` refers to non-existent `CemuLibretroLinux.cpp`. Licence: same MPL-2.0; bundles `libretro.h` (MIT) and `libretro_vulkan.h` — fine.
**Verdict:** Not a base (GUI/input/audio rewritten for libretro; 27 behind; Linux/Android/win assumptions). Valuable for: single-surface TV+GamePad composition math, controller→VPAD/WPAD mapping reference, embedded graphic packs, multi-title lifetime fixes, async-compile descriptor fix, crash diagnostics. `switch2` branch is a probe (not usable) **[V]**.

---

## 3. SSimco/Cemu  (Android)

**(a) Reachable:** yes.
**(b) Branches:** `main` (= upstream snapshot `3310f3b8` 2026-09-10, 0 ahead, stale: 120 behind), `android` (tip `7c2324ed` 2026-07-02, 21 commits, 2026-07-01..07-02), `android-port` (tip `8759323e` 2026-04-27; 287 commits, history from 2023-01-29, 242 by SSimco + 40 by Exzap(upstream)…). **No commits in the last 90 days on any branch** — no development since 2026-07-02 **[V]**. Cannot tell whether an upstream PR exists **[U]**.
**(c) Base:** `android`: merge-base `c2e807f8` (2026-06-30), 175 behind / 21 ahead (rebased, clean series). `android-port`: merge-base `02383542` (2026-04-18), 249 behind / 287 ahead (old, long-running; superseded by `android`).
**(d) Content of `android` (353 files, +34k, ~half Kotlin app under `src/android/`):** a series of **well-factored, upstreamable commits** (conventional "area: message"):

| Commit | What | Files | PS5 relevance |
|---|---|---|---|
| `7d04612d` UI: atomics for window handle display/surface | `WindowHandleInfo::display/surface` become `std::atomic<void*>` + move ops; adds `Backend::Android` | `src/gui/interface/WindowSystem.h`, Vulkan/Metal/imgui users | **Yes** – surface set/cleared from another thread (needed when the renderer runs on its own thread and the display handle arrives asynchronously) |
| `4f64e118` Vulkan: Android surface & recreation | `VK_KHR_android_surface`, swapchain recreate on surface loss | `SwapchainInfoVk.cpp/.h`, `VulkanRenderer.cpp`, `VulkanAPI.h` | **Pattern only** – shows how to add a platform surface type + recreate path; PS5 needs its own surface ext/WSI |
| `03e1aab3` Vulkan: conditionally enable renderer features | `samplerAnisotropy`, `geometryShader`, `occlusionQueryPrecise`, `depthClamp` only enabled if supported (was unconditional) | `VulkanRenderer.cpp` | **Yes** – 10-line robustness change, applies to RADV-on-PS5 if any feature is missing |
| `67057142` custom drivers via libadrenotools | Adreno-only | `VulkanAPI.cpp` etc. | **No** (Adreno/Bionic) – but shows an "externally loaded Vulkan driver" hook (`VulkanAPI.cpp +136`) relevant to loading PS5's bundled RADV statically/dlopen **[I]** |
| `e3d04434` BCn software decoders | CPU decode for devices w/o BC | `LatteTextureLoader.h +241` | **No** (RADV has BC) |
| `54f043c0` fcontext fiber | `src/util/Fiber/FiberFContext.*`, `FiberUnix`→`FiberUContext` rename | | **Maybe** – only if PS5 libc lacks working `ucontext` **[U]** |
| `9f72963d` coreinit: pause/resume | `CafeSystem` pause API, `coreinit_Thread` | `CafeSystem.cpp/.h`, `coreinit_Thread.cpp` | **Yes** – PS5 suspend / PS-button menu needs it |
| `bd076fe7` audio: set audio delay | `audio/IAudioAPI` | | Maybe |
| `e43871fa` swkbd callbacks | decouples software keyboard from wx (callbacks) | `swkbd.cpp/.h` | **Yes** – controller-only UI needs an on-screen keyboard hook |
| `43d37664` input: Android input APIs + `Device/DeviceController` | generic "device controller" (virtual pad with rumble/motion hooks) | `src/input/api/Android/*`, `src/input/api/Device/*`, `InputManager.cpp`, `ControllerFactory.cpp` | **Pattern** for a PS5 pad provider (`DeviceController` base is platform-neutral) |
| `1d9bdd99` input: override button and axis values | virtual input injection on `EmulatedController` | `src/input/emulated/EmulatedController.cpp/.h` | **Yes** (small; touch-overlay/virtual input) |
| `b9febc42` GameProfile refactor | encapsulation + accessors so UI outside wx can edit profiles | `GameProfile.h/.cpp`, `wxgui/GameProfileWindow.cpp` | **Yes** – per-title settings without wx |
| `e75d2fe9` FileStream refactor | pluggable FileStream; Android SAF | `src/Common/android/*`, `FileStream_unix.*` | Low (PS5 has POSIX paths) |
| `7157325c` CMake/vcpkg Android | `CemuBin` becomes a **static library** + JNI shared lib; `add_subdirectory(src/android/app/src/main/cpp)` | `CMakeLists.txt`, `src/CMakeLists.txt` | **Pattern** for "core as static lib + platform front-end" (cleaner than nx's separate source list) |
| `f0ebba6b` android app | Kotlin/Compose UI + JNI "Native*.cpp" facade (`NativeEmulation`, `NativeSettings`, `NativeInput`, `NativeGameTitles`, `NativeGraphicPacks`, `NativeAccount`, `WuaConverter`) | `src/android/app/src/main/cpp/*.cpp` | **Best example of a C++ frontend-facing API** over `CafeSystem`, `InputManager`, `CafeTitleList`, `GraphicPack2`; Kotlin side irrelevant |
| GamePad | TV and pad each get a separate Android surface (`canvas_main`/`canvas_pad`, `pad_open`); "replace TV with pad view" is done by setting the TAB keystate (`NativeEmulation_setReplaceTVWithPadView`) | `NativeEmulation.cpp:221-225,289-305` | Confirms the upstream TAB mechanism is the single-screen hook |

`gui/CMakeLists.txt` on this branch: `ENABLE_WXWIDGETS` → wxgui, `ANDROID` → `androidgui` (`AndroidWindowSystem.cpp`, 118 lines) – i.e. **wx kept for desktop, a second WindowSystem implementation selected by platform** – the least invasive approach and the one most compatible with upstream **[V]**.
JIT: no x64 changes; aarch64 only via upstream backend **[V]**.
**(e) Advertised vs actual:** no README for the fork beyond `docs: add Android build steps` (`7c2324ed`); commits are human-style and small. No AI markers found **[V]**. Licence follows upstream (MPL-2.0); adds stb (public domain) and libadrenotools (submodule; separate licence **[U]**).
**Verdict:** Highest-quality *upstream-style* diffs; **stale** (no commits since 2026-07-02, 175 behind). Rebase-able, small. Cherry-pick the platform-neutral commits listed above.

### 3b. Meltedvulture/Cemu
Reachable. One branch `android-port`, tip `8759323e` (2026-04-27) – **identical to `ssimco/android-port`** (`git rev-list --left-right --count` = 0 0). No unique commits, no activity: a plain mirror/fork of SSimco's old branch. **Ignore; nothing to port.** (Whether it is a GitHub-fork **[U]**.)

---

## 4. CemuExtend/CemuExtend

**(a) Reachable:** yes.
**(b) Branches:** `main` (tip `4792e9f8`, 2026-10-23), `feature/cemod-web-ui` (2026-08-29), `feature/webview-react-frontend` (2026-08-28), `fix/aqua-overlay-keyboard-input` (2026-09-01), `agent/trusted-cemod-late-release` (2026-08-13), `rewrite/rust` (2026-08-31, "Record rewrite pause checkpoint" — paused). Cadence: 248 commits on `main` since 2026-07-14 (207 by "fooly", 20 "Yuki", 9 kaoru767, 4 ai0325…); 13 in last 90 days; **0 in last 30** → activity has dropped **[V]**.
**(c) Base:** merge-base `acb105bd` (2026-07-13) → **164 behind, 248 ahead** on `main`.
**(d) Content:** 1,467 files, +226k/−74k (includes a project-wide reformat `a7ef9d44`, which also churns `x86Emitter.h`, `ShaderSerializer.cpp`, Metal files – so raw diffstat overstates real change).
- **Not a platform port.** It is a desktop *mod platform*: `.cemod` packages and permission model (`src/Cafe/tests/CemodPackageTests.cpp`), **WUPS/WUMS plugin runtime** (`src/Cafe/HW/Espresso/WupsRuntime.cpp` 1.7k, `WupsServices.cpp` 5.2k, `WupsFunctionPatcher.cpp`, `WumsBinary.cpp`), built-in **TCPGecko server** (`src/Cafe/HW/Espresso/TcpGecko/*`), CEF/WebView React UI + Vulkan overlay (`src/webview/*`, `ui/`, `f46a7ce0` "Add CEF Vulkan overlay integration"), keyboard/mouse/clipboard/mic host services.
- wx: **kept** (still adds wx plugin-manager dialogs `6d6148ae`, `4792e9f8`).
- Architecture idea of interest: `src/application/` (≈13.6k lines) – facade layer between core and any UI (`EmulationController`, `TitleCatalog`, `SaveFacade`, `GraphicPackFacade`, `InputSettingsFacade`, `ApplicationHost::HostBindings` with `IWindowMetrics/IWindowControl/ICanvasHost…`), with unit tests. It is a clean-ish dependency-inversion design **but** tightly coupled to their mod/web UI (`CemodManagerFacade`, `HostBindings::cemodWebUi`) and unproven outside their app **[I]**.
- Rust rewrite (`rewrite/rust`: crates `cex-cpu`, `cex-gpu`, `cex-memory`, …) – paused, scaffolding + "C++ oracle" tests; not usable.
- Other: `cmake/CheckArchitecture.cmake`, `85dba3e0` "synchronized native GamePad hosting" (desktop two-window GamePad), docker cross builds.
**(e) Flags:** **heavily AI-generated**: `AGENTS.md` (Japanese, "build with ./docker-build.sh"), `.agents/skills` (~9.7k lines), `skills-lock.json`, 14 commits with `Co-Authored-By: Claude …`/"Authored by Codex", branches named `codex/*` and `agent/*` **[V]**. Large feature surface that expands attack surface (arbitrary native "TrustedNative" mods, network proxy, CEF) — unsuitable for a console homebrew. CEF is not available for PS5 **[I]**.
**Verdict:** Unsuitable as base or source. Only conceptual reuse: the facade/host-binding layering idea (re-implement, don't copy). Do not adopt WUPS/TCPGecko unless later requested.

---

## 5. techphenom/Cemu-GP  (real Wii U GamePad hardware on Linux)

**(a) Reachable:** yes.
**(b) Branches:** `main` (tip `7afa7c93`, 2026-10-09), `steamos-appimage` (tip `0514d3d5`, 2026-10-14, +4 commits: AppImage build, GamePad speaker audio IPC 1.2). 19–23 commits in a burst 2026-10-09..10-14; **nothing since** (≈ 2 months) **[V]**.
**(c) Base:** merge-base `fced55a9` (2026-10-06) → **83 behind, 19 ahead** (`main`), 23 ahead (`steamos-appimage`).
**(d) Content (143 files, +15.8k):** "Cemu with Wii U GamePad support" = a Linux-only external **GamePad bridge** (`gamepad-bridge/`, C, hosts a Wi-Fi network with an RT5572 USB adapter to talk to a real GamePad) plus Cemu side: `src/Cafe/GamePad/GamePadSink.cpp` (587), `drcbridge_ipc.h`, `GamePadBridgeProcess.cpp`; **async DRC framebuffer readback** `src/Cafe/HW/Latte/Renderer/Vulkan/VulkanDrcCapture.cpp` (records copy into the current cmd buffer, harvests when it finishes, 3 slots — avoids a full GPU stall, commit `301c666b`); **present gate** `VulkanPresentGate.cpp` (hold TV frames K ms to sync TV/pad, `cc6aa280`, `bad18b06`); `input/api/GamePadBridge/*`, VPAD merging (`6eed05e6`); wx dialogs for setup (kept wx).
**(e) Flags:** README says it was "shared with the Cemu team's permission" (unverified **[U]**). Requires Linux hostapd-class networking and a specific Wi-Fi chipset → **not applicable to PS5** (no equivalent adapter/driver stack; PS5 USB Wi-Fi support unknown **[U]**). Single-author burst; no AI markers found (no `CLAUDE.md`/`AGENTS.md` in tree **[V]**).
**Verdict:** Unsuitable for PS5 as a feature. Only reusable idea: *non-stalling DRC readback* (`VulkanDrcCapture.cpp`) if I ever stream the GamePad image elsewhere (e.g. DualSense/remote screen) — otherwise skip.

---

## 6. Comparison table

| | **Cemu-nx** | **cemu-libretro** | **SSimco `android`** | **Meltedvulture** | **CemuExtend** | **Cemu-GP** |
|---|---|---|---|---|---|---|
| Reachable | yes | yes | yes | yes | yes | yes |
| Default / key branches | `main` | `libretro` (+`switch2`, `pr45-test`) | `main` (stale), `android`, `android-port` | `android-port` only | `main` (+5 feature/rewrite) | `main`, `steamos-appimage` |
| Last commit | 2026-12-17 | 2026-12-18 (bot) / 12-20 `switch2` | 2026-07-02 | 2026-04-27 | 2026-10-23 | 2026-10-14 |
| Status | very active (38 commits/30 d) | active, main slowing | **stale** (0/90 d) | mirror, dead | stalled (0/30 d), rewrite paused | stalled (burst Oct) |
| Merge-base (date) | `2a7f632d` (2026-12-17) | `b487cb70` (2026-11-10) | `c2e807f8` (2026-06-30) | `02383542` (2026-04-18) | `acb105bd` (2026-07-13) | `fced55a9` (2026-10-06) |
| Behind / ahead (vs `origin/main`) | 0 / 147 | 27 / 475 | 175 / 21 (`android`); 249 / 287 (`android-port`) | 249 / 287 (= ssimco android-port) | 164 / 248 | 83 / 19 |
| wx handling | not built; `PLATFORM_SWITCH` CMake branch + own `CemuBin` source list; `WindowSystemSwitch.cpp` | **deleted** (`src/gui/wxgui` gone); stub `LibretroWindowSystem.cpp` | kept for desktop; `androidgui/AndroidWindowSystem.cpp` chosen by `ANDROID`; `CemuBin` → static lib | same as SSimco | kept; adds wx dialogs + CEF web UI | kept; adds wx dialogs |
| Frontend interface | separate launcher NRO + `switch.ini` handoff; ImGui in-game menu | libretro API + core options | JNI `Native*.cpp` facade + Kotlin app | – | `src/application` facades + WebView | wx settings panel + external bridge process |
| Single-display GamePad | `SwitchGamePadLayout` composite (right/left/below/above/pad-only) | `LibretroScreenLayout` (Tv/GamePad/SideBySide/TopBottom/PiP) composited into one frontend image | two surfaces, or TAB-swap to show pad on main | – | desktop 2nd window ("native GamePad hosting") | real hardware GamePad (not single display) |
| Touch / motion | HID touchscreen, Joy-Con mouse as touch; six-axis; MotionPlus emu | mouse/touch→GamePad touch + cursor; frontend sensors | touch overlay, device/controller motion | – | n/a | real GamePad hardware |
| Audio backend | `IAudioAPI` subclasses (audout, audren) | `LibretroAudioAPI` ring buffer + audio-thread option | Android (`audio` delay API; backend cubeb/oboe **[U]**) | – | unchanged (cubeb) | adds GamePad speaker IPC |
| JIT/CPU | aarch64 backend edits; **W^X arena + jump-table indirection** (portable idea); x64 untouched | x64: free-on-unload + leave-recompiler fix; force-interpreter env | none | – | x64 emitter reformat only (churn) | none |
| Vulkan | VI surface, pipeline cache budgets, **guest-memory import + snapshot cache**, fewer GPU stalls | frontend-owned device, no swapchain, queue lock, feature negotiation | Android surface, conditional features, custom driver | – | CEF overlay | async DRC readback, present gate |
| Useful for PS5 | **High (reference + patterns)** | Medium (layout math, lifecycle, input) | **High for small neutral commits**, otherwise reference | none | none/idea-only | none |
| Unsuitable | Deko3D, LSFG/Mako (GPL-3), Horizon code, Switch memory | wx/SDL/cubeb deleted, libretro coupling, 6.7k-line core file | Kotlin/JNI/SAF/Adreno/BCn | everything | CEF/WUPS/TCPGecko, AI-generated sprawl, Rust rewrite | Linux Wi-Fi bridge |
| AI-generated markers | none found | `CLAUDE.md`/`AGENTS.md`, co-author trailer (`c20930cb`) | none | – | **extensive** (AGENTS.md, `.agents/skills`, Codex/Claude trailers) | none found |
| Licence | MPL-2.0 + **GPL-3.0 third_party** (lsfg-vk, Mako) | MPL-2.0 (+MIT headers) | MPL-2.0 (+stb PD; libadrenotools **[U]**) | MPL-2.0 | MPL-2.0 | MPL-2.0 (permission claim **[U]**) |

---

## 7. Recommendation

**Starting point: upstream `cemu-project/Cemu` `main` (currently `2a7f632d`) + a new PS5 platform layer. Do not fork from any of the six.**

Reasons:
1. Upstream already has the three seams a port needs: `WindowSystem.h` (wx isolated, #1633), optional wx/SDL (#1895) and FreeBSD buildability (#1632). The only upstream-shaped precedent for a second GUI is SSimco's `androidgui` (selected in `src/gui/CMakeLists.txt`) — follow that shape: `src/gui/ps5gui/` (or `src/platform/ps5/`) + `ENABLE_PS5` CMake branch.
2. The only fork that is current with upstream and a *console, no-window-system, controller-only* port is Cemu-nx — but its code is Horizon/aarch64/Deko3D/GPL-mixed and edited into core files under `#if __SWITCH__`. Use it as a design reference.
3. libretro deleted features/backends and is 27 behind; Android is stale; CemuExtend/Cemu-GP solve unrelated problems.
4. Keep the x64 PPC recompiler and Vulkan backend untouched initially (no fork touches the x64 backend meaningfully). Add PS5-specific pieces behind small interfaces.

### Concrete items to port / adapt (by pattern unless noted)

**A. Entry point, lifecycle, WindowSystem (reference: Cemu-nx)**
- `nx/main:src/platform/switch/WindowSystemSwitch.cpp` `CommonInit`/`CommonShutdown`/title launch (`~L533–700`, `L825–900`) → template for PS5 `main`: the exact headless init order that works without wx. Re-implement; do not copy Horizon calls.
- `nx/main:src/gui/interface/WindowSystem.h` addition `Backend::ViNN` ⇒ add `Backend::PS5` (naming only).
- `ssimco/android` `7d04612d` – atomic `WindowHandleInfo` (apply nearly verbatim; `src/gui/interface/WindowSystem.h`).
- `ssimco/android` `src/gui/androidgui/AndroidWindowSystem.cpp` + `src/gui/CMakeLists.txt` – 118-line skeleton for the PS5 WindowSystem.
- Optional CMake style: `ssimco/android` `7157325c` makes `CemuBin` a static lib consumed by a platform target (cleaner than Cemu-nx's duplicate source list).

**B. Single-display GamePad**
- Use upstream's existing TAB / VPAD `is_screen_active(_toggle)` path (`LatteRenderTarget.cpp:1020-1045`) as the base: map e.g. PS/Touchpad/L3+R3 to it (no code in renderer).
- Optional composite layouts (side-by-side, below, PiP): port the layout *math* from `libretro/libretro:src/libretro/LibretroDRC.h` (`LibretroDRC_ComputeViewport`) and Cemu-nx's `SwitchGamePadLayout` handling in `WindowSystemSwitch.cpp`; both render the DRC into the main swapchain image through the output-shader blit in `VulkanRenderer` (`backbufferBlit_*`). Needs a small, reviewable patch to `VulkanRenderer.cpp`; keep it under a `PS5` guard or a generic "composite layout" setting.
- Touch: DualSense touchpad/touchscreen → GamePad touch via `VPADController`; reference `libretro 1c675489` (raw touch coords + cursor) and `nx SwitchInput.cpp` (pointer-as-touch). Motion: `ControllerBase::has_motion/get_motion_sample` pattern (`nx SwitchInput.cpp:175-185`).

**C. Input / audio / UI plumbing**
- `ssimco/android` `43d37664` (`src/input/api/Device/DeviceController.*`) + `1d9bdd99` (override axis/button) – neutral building blocks for a PS5 pad provider.
- `ssimco/android` `b9febc42` (GameProfile refactor), `e43871fa` (swkbd callbacks), `9f72963d` (CafeSystem pause/resume), `bd076fe7` (audio delay).
- Audio: new class behind `IAudioAPI` (pattern from `nx AudrenAPI.cpp` / `libretro LibretroAudioAPI.cpp` lock-free ring; AX pacing ideas `libretro 8f13bc46`).
- In-game menu: ImGui overlay (`nx SwitchOverlay.cpp`) driven by the pad; avoid porting the 8.6k-line SDL launcher.

**D. Vulkan / GPU (verify on RADV/PS5 before trusting)**
- `ssimco/android` `03e1aab3` – conditional feature enabling (apply as is).
- Cemu-nx guest-memory import path: `VKRGuestBufferCache.{h,cpp}`, `PrepareGuestDraw` changes in `VulkanRendererCore.cpp` (`e859511e`), `MemMapper::SetGuestMemoryImportRequired`, `6bea7614` — candidate for GPU-bound gains on unified memory, **needs `VK_EXT_external_memory_host` on PS5 RADV [U]** and a measurable baseline before adoption. Credit/lead: TheAJLive's *Cemu-NX2* `dcfa572f` (not investigated).
- Cemu-nx `VKRMemoryManager.cpp` texture eviction grouping + merged `vkFlushMappedMemoryRanges` — only if memory pressure appears.
- libretro: feature-gating pattern (`g_libretroVkHas*`) and async-compile descriptor fix `6800dbe3` (check whether upstream already fixed: **[U]**).
- Do **not** port: Deko3D, Mako/LSFG (GPL-3 + Lossless DLL), BCn software decode, Adreno loader.

**E. JIT / memory (x86-64)**
- Cemu-nx `SwitchJit.cpp` + `PPCRecompiler.{h,cpp}` jump-table accessors (`GetJumpTableEntry/SetJumpTableEntry/EnsureWritableJumpTableEntry`) and "retired functions stay executable until all cores stop" logic: **pattern** for (i) a W^X-safe code arena if PS5 requires RW/RX aliasing and (ii) shrinking/lazily committing the direct jump table if PS5 cannot reserve the large VA range. Both are **[U]** until PS5 memory rules are tested; adapt `BackendX64.cpp:1353` (`P_RWX` allocation) rather than copy the aarch64 changes.
- libretro `PPCRecompilerX86_freeExecutableMemory()` and `PPCRecompiler_lookupTableFaultInfo()` (crash diagnostics for jump-table faults) — useful for a PS5 boot log; port small pieces.
- Cemu-nx `switch_stubs.cpp`/`SwitchPosixCompat.cpp` – checklist of POSIX symbols a console libc may lack (sysconf, pipe, posix_memalign, pthread_sigmask…); PS5 list **[U]**.
- Fibers: if PS5 libc has no `ucontext`, take `ssimco/android` `54f043c0` (`FiberFContext.*`, Boost.Context).

**F. Generic emulation fixes in Cemu-nx not yet in upstream `main`** (all verified "not in origin/main"; small, GPU/OS-neutral; evaluate each for correctness before taking):
`ae747ed5` (a title's GamePad view, `LatteRenderTarget.cpp`), `092761d5` (surface-copy dest dim, `LatteSurfaceCopy.cpp`), `49f2411c` (16-byte compressed hash, `LatteTextureCache.cpp`), `e2a5a272` (GX2 occlusion-query sync, `GX2_Query.cpp`), `685f3e92` (VulkanQuery invalidate), `bf5d6dc6` (clamp image extent ≥1), `ec6780bd` (replay scan-buffer copy), `8d836372` (VirtualHeap pool exhaustion), `84e7e8fd` (TCL ring size), `ff385391` (readback format), `037f9761` (FSC sorted listings), AX voice mix set `45404a04`/`6d9313e1`/`4584dc34`/`0d82cc07`/`12fbbf0c`/`3896d494`, `e9ed135a` (toy-portal accessory), `14627bd1` (nsysnet select), `0161f6ac` (FSC host listing no-throw), H.264 fixes `6cebb905`/`005039cf`. These are upstream-PR-shaped (several are merged PRs #1893/#2047/#2048/#2050 per `235e6e1e`, `c3a9217c`, `96a5c3a7`, `52115e87`); check upstream PR status before duplicating **[U]**.

**G. Explicit "do not take"**: Deko3D renderer, LSFG/Mako/lsfg-deko3d (GPL-3), launcher NRO, SMB/libusbhsfs, GameShare, SaltyNX, libretro API layer & translations, Android Kotlin app/SAF/Adreno code, CemuExtend (all), Cemu-GP bridge, Meltedvulture (mirror).

### Risks / open items
- GitHub API denied: stars, issues, upstream open PRs, release artefacts, licences-as-detected, "is fork" flags all **[U]**. Re-check with an attached `add_repo`/`gh` before relying on activity claims.
- Cemu-nx and libretro both rely on a single maintainer; syncing is manual — do not depend on them upstream-wise.
- `TheAJLive/Cemu-NX2` (credited in `e859511e`) and Cemu-nx's `dcfa572f` source may hold further Vulkan perf work — **not investigated**, candidate follow-up.
- PS5-specific unknowns that determine which of the above patterns apply: JIT memory model (W^X?), VA reservation limits (guest 4 GiB + jump table), `ucontext` availability, `VK_EXT_external_memory_host` on RADV/PS5 winsys, WSI/display surface API, audio output API. Not verifiable from these repos.
