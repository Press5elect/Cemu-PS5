# 02 — Cemu upstream architecture (porting view for a native PS5 build)

Upstream: `cemu-project/Cemu`, cloned at `/home/user/cemu-research/Cemu`, HEAD `2a7f632d` (2026-12-17, "Latte: Mask colorbuffer with invalid format"), which is `origin/main`. `git describe` gives `v2.6-438-g2a7f632d`. The last tag, v2.6, is from 2025-02-04, so the dev/nightly line is `main`. Submodules were not fetched.

Scope: overall architecture, build, platform layer, HLE, file systems, keys, audio, input, GamePad, storage. The PPC JIT, the Vulkan renderer internals and the forks are covered by other reports and are only touched on here where they meet the platform layer.

Labels used below:
- **[V] Verified**: seen in code. The path:line or function is given.
- **[I] Inferred**: an assumption or general knowledge that has not been checked in this tree.
- **[R] Recommendation.**

---

## 0. Executive summary: what blocks and what eases a no-wx, static, FreeBSD-like PS5 build

**Eases the port**

1. **Since July 2025, the core has no wxWidgets includes.** Commit `67de63be` (#1633, "Isolate wxWidgets code from non-GUI code") moved all wx code into `src/gui/wxgui`. `grep` finds no `#include <wx…>` or `wxgui/` include outside `src/gui/wxgui` [V]. The core reaches the GUI through one header only, `src/gui/interface/WindowSystem.h` (about 20 free functions plus a `WindowInfo` struct) [V].
2. **FreeBSD is an upstream target.** Commit `4efa40c5` (#1632, 2025-07-22, "Make it easy to build Cemu on BSD") added `BOOST_OS_BSD` / `__FreeBSD__` paths for byte swapping (`Common/precompiled.h:177-215`, `Cafe/HW/MMU/MMU.h:189`), clocks (`Common/unix/platform.cpp:12`, `util/highresolutiontimer/HighResolutionTimer.cpp:16,36`, `precompiled.h:504`), RAM and platform logging (`CafeSystem.cpp` `logCPUAndMemoryInfo` / `logPlatformInfo`, which uses `sysctlbyname("hw.physmem")` and prints "FreeBSD"), and `if (BSD) target_link_libraries(... execinfo ...)` (`src/CMakeLists.txt` end) [V]. BUILD.md has a FreeBSD section [V].
3. **Build options for the optional subsystems already exist:** `ENABLE_OPENGL` (#1887), `ENABLE_SDL` (#1895), `ENABLE_LIBUSB` (#1886), `ENABLE_CUBEB`, `ENABLE_DISCORD_RPC`, `ENABLE_HIDAPI`, `ENABLE_BLUEZ`, `ENABLE_FERAL_GAMEMODE`, `ENABLE_WAYLAND`, `ENABLE_WXWIDGETS` [V, `CMakeLists.txt:104-160`].
4. **`dlopen` appears only in GL/Vulkan loader code** (`VulkanAPI.cpp:147-199`, `OpenGLRenderer.cpp:265-280`). The rest is Windows `LoadLibrary`, which is not compiled on Unix [V].
5. **Boot needs no Nintendo system files.** OFL-licensed Noto replacements for the shared fonts are bundled (`bin/resources/sharedFonts/*.ttf`; the `CafeSystem.cpp:286-360` `LoadSharedData` fallback loads them). The NUS common key is hard-coded (`Cemu/ncrypto/ncrypto.cpp:342`). WUA and extracted titles need no keys. OTP/SEEPROM are only needed for online play [V].
6. **The GamePad can already be shown in one window.** The VPAD mapping has `kButtonId_Screen` "screen active / toggle" buttons, and `LatteRenderTarget.cpp:1011-1040` swaps the TV and DRC image on the main swapchain without a pad window [V].
7. **The audio, input and renderer backends are small, well-defined interfaces** (`IAudioAPI`, `ControllerProviderBase`/`ControllerBase`, `Renderer`) [V].

**Blocks the port (each needs work)**

1. **No upstream frontend exists other than wx.** With `ENABLE_WXWIDGETS=OFF`, `CemuGui` is an INTERFACE target holding only include dirs (`src/gui/CMakeLists.txt`). Every `WindowSystem::*` symbol is then unresolved, and so are the startup steps that live inside `CemuApp::OnInit` (path setup, MLC creation, `ActiveSettings::Init`, `LatteOverlay_init`, `InitializeGlobalVulkan`) and inside `MainWindow::FileLoad` (title launch plus renderer/canvas creation) [V]. A PS5 frontend must provide all of these (about 1–2 kLOC) [I].
2. **CMake hard-requires X11 and GTK3 on `UNIX AND NOT APPLE`** (`CMakeLists.txt` `find_package(X11 REQUIRED)`, `find_package(GTK3 REQUIRED)`). `src/Common/CMakeLists.txt` links `X11::X11`. `Common/platform.h:8-17` unconditionally includes `<X11/Xlib.h>` for Linux **and BSD**. `main.cpp:267-269` calls `XInitThreads()` on BSD. `src/CMakeLists.txt` defines `VK_USE_PLATFORM_XLIB_KHR`/`XCB_KHR` on non-Apple Unix [V]. These need a new platform guard (e.g. `CEMU_PLATFORM_PS5`) [R].
3. **Fibers use `ucontext`** (`util/Fiber/FiberUnix.cpp`: `getcontext`/`makecontext`/`swapcontext`, 2 MiB `malloc` stack per guest thread). The HLE scheduler (`coreinit_Thread.cpp:1027-1384`) runs **every** PPC thread on a fiber [V]. If the PS5 libc lacks `ucontext`, or `swapcontext` does a `sigprocmask` syscall (it does on FreeBSD [I]), a small assembly context switch is required [R].
4. **Vulkan is loaded with `dlopen("libvulkan.so")`** (`VulkanAPI.cpp:147-160`) and `VK_NO_PROTOTYPES` is used. A static RADV needs `vkGetInstanceProcAddr` taken from the linked driver, and surface creation (`VulkanRenderer::CreateFramebufferSurface`, `VulkanRenderer.cpp:1683`) needs a `VK_KHR_display` path (covered by the Vulkan report).
5. **The JIT code arena is mapped RWX with `mmap`** (`BackendX64.cpp:1353` → `MemMapper::AllocateMemory(..., P_RWX)` → `MemMapperUnix.cpp` `PROT_READ|PROT_WRITE|PROT_EXEC`). A 4 GiB `PROT_NONE` reservation with `mprotect` commits (`MMU.cpp:129-146`) and a 512 MiB reserved jump table (`PPCRecompiler.cpp:687`) also have to work on the PS5 kernel (covered by the JIT report).
6. **curl and OpenSSL are linked by the core** (`CemuCafe` links `CURL::libcurl`, `PUBLIC OpenSSL::SSL`). OpenSSL is used for hashing in core paths (`FetchShader.cpp`, `VulkanPipelineStableCache.cpp`, `FST.cpp`, `iosu_crypto.cpp`) [V]. Both must be cross-built statically, or curl stubbed for an offline build.
7. **POSIX bits that PS5 libc may lack:** `execinfo` backtrace (`ExceptionHandler_posix.cpp`), `getifaddrs` (only under `BOOST_OS_LINUX`, so not on the BSD path), BSD sockets for `nsysnet`, `std::filesystem` in libc++, `pthread_setname_np` (`util/helpers/helpers.cpp:151`) [V for usage, I for PS5 availability].

---

## 1. Build system and dependencies

### 1.1 CMake skeleton [V]
- `CMakeLists.txt`: `cmake_minimum_required(3.21.1)`, `project(Cemu VERSION 2.0.0)`, **`CMAKE_CXX_STANDARD 20` REQUIRED**. LTO (IPO) is on for Release/RelWithDebInfo. vcpkg is enabled by default (`ENABLE_VCPKG ON`) through the `dependencies/vcpkg` submodule with overlay ports; on Windows the triplet is `x64-windows-static`.
- Version is injected through `EMULATOR_VERSION_MAJOR/MINOR/PATCH` (defaults 0.0.0, set by CI) and `EMULATOR_HASH` (from `git log`).
- `src/CMakeLists.txt` adds the subdirectories `Common gui Cafe Cemu config input audio util imgui resource` and builds `CemuBin` from `main.cpp mainLLE.cpp`, linking `CemuAudio CemuCafe CemuCommon CemuComponents CemuConfig CemuGui CemuInput CemuUtil` (+ SDL3). On non-Apple Unix: `-z noexecstack`, strip-debug. On `BSD`: `execinfo SPIRV-Tools SPIRV-Tools-opt`.
- It fails if pointers are not 64-bit.
- PCH: `src/Common/precompiled.h` (includes boost/predef, fmt, nowide, `namespace fs = std::filesystem` at line 76).

### 1.2 Options [V] (`CMakeLists.txt:104-160`, BUILD.md table)
| Option | Default | Notes for PS5 |
|---|---|---|
| ENABLE_VCPKG | ON | **OFF**: cross-build the dependencies with the PS5 toolchain. |
| ALLOW_PORTABLE | ON | Defines `CEMU_ALLOW_PORTABLE`; only used in wx `DeterminePaths`. |
| ENABLE_VULKAN | ON | Keep. |
| ENABLE_OPENGL | ON (non-Apple) | **OFF**. GL uses `dlopen` of libGL/libEGL. |
| ENABLE_METAL | Apple only | OFF. |
| ENABLE_WXWIDGETS | ON, "Currently required" | **OFF** + new frontend. |
| ENABLE_SDL | ON | OFF, unless an SDL3 PS5 port is used for pads. |
| ENABLE_CUBEB | ON | OFF; write a native backend. |
| ENABLE_DISCORD_RPC | ON | OFF (Unix-domain sockets). |
| ENABLE_HIDAPI | ON | OFF (Wiimote). |
| ENABLE_LIBUSB | ON | OFF (Skylander/Infinity/Dimensions portals through `nsyshid/BackendLibusb.cpp`). |
| ENABLE_BLUEZ / ENABLE_WAYLAND / ENABLE_FERAL_GAMEMODE | ON (Linux/BSD) | OFF. |
| ENABLE_XINPUT/DIRECTINPUT/DIRECTAUDIO/XAUDIO | Windows only | n/a |
| CEMU_CXX_FLAGS | "" | Use `-march=znver2`. |

**Unconditional `find_package` calls** [V] (`CMakeLists.txt:162-176`): Threads, CURL, pugixml, RapidJSON, Boost{program_options, filesystem, nowide}, libzip, glslang, ZLIB, zstd, OpenSSL{Crypto,SSL}, glm, fmt ≥ 12.1, PNG. On `UNIX AND NOT APPLE`: X11 and GTK3 REQUIRED (Wayland only if enabled).

### 1.3 Dependency inventory: core vs GUI [V unless marked]
| Dependency | How it is obtained | Who uses it | Needed for a no-wx core? |
|---|---|---|---|
| **fmt ≥ 12.1** | vcpkg | everywhere (PUBLIC on CemuCommon) | **Yes** |
| **Boost** headers: container, algorithm, tokenizer, random, signals2, optional, static_string, ptr_container, predef, iterator, dynamic_bitset, bind | vcpkg | core | **Yes** (header-only) |
| Boost.Nowide | vcpkg | CemuCommon PUBLIC; `boost::nowide::widen/narrow` in core | **Yes** (small compiled lib) |
| Boost.ProgramOptions | vcpkg | `config/LaunchSettings.cpp` only | Optional (only for CLI parsing) |
| Boost.Filesystem | requested by `find_package` | no `#include <boost/filesystem>` in tree | **No**. Drop it from `find_package` [R]. |
| **glslang** (15.1.0 pinned) | vcpkg | CemuCafe (GLSL→SPIR-V at runtime for Vulkan) | **Yes** |
| **zlib** | vcpkg | FileCache (shader cache), zlib125 HLE, etc. | **Yes** |
| **zstd** | vcpkg | CemuCafe, ZArchive | **Yes** |
| **ZArchive** | submodule `dependencies/ZArchive` (Exzap) | `.wua` reading (`fscDeviceWua.cpp`) | **Yes** (if WUA is supported, and it should be) |
| **OpenSSL** (Crypto+SSL) | vcpkg | CemuCafe PUBLIC; hashing in FetchShader/pipeline cache/FST; iosu_crypto, act, boss, ccr_nfc | **Yes** (libcrypto at least) |
| **curl** (openssl backend) | vcpkg | nlibcurl HLE, nn_olv, IOSU boss, napi | **Yes** at link time; only used at runtime for online features |
| **pugixml** | vcpkg | CemuCafe (title meta XML, controller profiles) | **Yes** |
| **glm** | vcpkg | CemuCommon, input | **Yes** (header-only) |
| tinyxml2 | in tree, `src/util/tinyxml2` | `config/XMLConfig.h` (settings.xml) | **Yes** (in tree) |
| **imgui** | submodule | `imguiImpl` (overlay, notifications) linked by CemuCafe | **Yes** (Vulkan backend `src/imgui/imgui_impl_vulkan.cpp` is a Cemu copy) |
| **ih264d** | in tree, `dependencies/ih264d` (Android libavc, Apache-2.0) | H264 HLE (video playback) | **Yes**; uses SSSE3/SSE4.2 C intrinsics on x86-64 |
| Vulkan-Headers | submodule | Vulkan backend | **Yes** |
| xbyak_aarch64 | submodule | ARM64 JIT backend only | No (the x64 backend uses Cemu's own emitter) |
| cubeb | submodule / vcpkg | `CemuAudio` | No (replace) |
| SDL3 (3.4.x) | vcpkg | input SDL provider; main.cpp `SDL_SetMainReady` | No |
| wxWidgets 3.3.3 | vcpkg + overlay port | `CemuWxGui` only | **No** |
| GTK3, X11, Wayland, dbus, tiff | vcpkg / system | wx / X11 platform glue | **No** |
| **libzip** | vcpkg | linked only by `src/gui/wxgui/CMakeLists.txt:157` (save import/export, graphic-pack download) | **No** (drop from top-level `find_package`) |
| **RapidJSON** | vcpkg | only wxgui (graphic-pack downloader, ChecksumTool) | **No** |
| **libpng** | vcpkg | `Cafe/HW/Latte/Renderer/Renderer.cpp:9` includes `<png.h>` but makes no png calls (screenshot saving goes through a GUI callback); wxgui | **No** (remove the stray include) |
| libusb, hidapi, bluez | vcpkg / system | USB portals, Wiimote | No |
| gamemode | in tree | Linux only | No |
| metal-cpp | submodule | Apple only | No |

### 1.4 Compiler / standard [V]
C++20 is required. BUILD.md recommends Clang ≥ 15 for Linux/FreeBSD, notes clang-14 issues, and says LLVM ≤ 13 is unsupported on macOS. The code relies on `__attribute__((ms_abi))` (`ATTR_MS_ABI` on `PPCREC_JUMP_ENTRY`, `PPCRecompiler.h:126`), which clang supports. Warning suppressions for clang are in `src/CMakeLists.txt`.

### 1.5 Licences [V for Cemu, I for most dependencies]
- **Cemu: MPL-2.0** (`LICENSE.txt`) [V]. It is file-level copyleft: modified Cemu files must stay MPL and their source must be offered, but MPL code can be statically linked with differently licensed code. A static PS5 binary is fine as long as the source of the MPL files is provided.
- Bundled shared fonts: **Noto Sans (SIL OFL 1.1)**, per the metadata strings inside `CafeStd.ttf` [V]. They are redistributable with the OFL notice.
- ih264d: Apache-2.0 (`dependencies/ih264d/NOTICE`) [V].
- [I] fmt MIT; Boost BSL-1.0; glslang BSD-3/Apache-2.0/MIT mix (it also contains GPLv3-with-Bison-exception files in the HLSL grammar, which should be checked when HLSL is off); zlib zlib; zstd BSD (dual GPLv2); OpenSSL 3 Apache-2.0; curl curl/MIT-style; pugixml MIT; tinyxml2 zlib; glm MIT; imgui MIT; ZArchive (Exzap) permissive, to be verified once the submodule is fetched; Vulkan-Headers Apache-2.0/MIT; SDL3 zlib; cubeb ISC.
- **Static-linking caution [I]:** libusb (LGPL-2.1) and wxWidgets (LGPL + exception). Both are excluded in a PS5 build. Mesa/RADV is MIT.

---

## 2. Code layout and layering

### 2.1 Directory map [V]
| Directory | CMake target | Contents |
|---|---|---|
| `src/Cafe` | `CemuCafe` | Everything emulated: `CafeSystem.cpp` (system lifecycle), `HW/Espresso` (PPC interpreter + recompiler + debugger/GDB stub), `HW/Latte` (GPU: core, legacy shader decompiler, renderers OpenGL/Vulkan/Metal), `HW/MMU`, `HW/AI`, `HW/SI`, `HW/ACR`, `OS/libs/*` (HLE modules), `OS/RPL` (RPL/RPX loader), `IOSU/*`, `Filesystem` (fsc + devices), `TitleList`, `GameProfile`, `GraphicPack`, `Account`, `GamePatch.cpp` |
| `src/Cemu` | `CemuComponents` | FileCache, Logging, ExpressionParser, PPCAssembler, ncrypto, napi (online), nex (PRUDP/friends), Tools/DownloadManager, DiscordPresence |
| `src/Common` | `CemuCommon` | precompiled.h, platform.h, betype.h (big-endian types), MemPtr, ExceptionHandler (posix/win32), `unix/` (FileStream_unix with case-insensitive lookup, platform.cpp), `windows/`, cpu_features, socket.h, SysAllocator |
| `src/util` | `CemuUtil` | Fiber (Unix/Win), MemMapper (Unix/Win), SystemInfo (Unix + Linux/Mac/Stub), highresolutiontimer, ThreadPool, crypto, ChunkedHeap, VirtualHeap, IniParser, tinyxml2, bootSound, ScreenSaver, Socket, libusbWrapper, DXGIWrapper, helpers |
| `src/config` | `CemuConfig` | `CemuConfig` (settings.xml schema), `ActiveSettings` (paths + effective settings), `LaunchSettings` (CLI), `NetworkSettings` |
| `src/input` | `CemuInput` | `InputManager`, `ControllerFactory`, `api/*` (providers), `emulated/*` (VPAD/WPAD/Pro/Classic/Wiimote), `motion/*` |
| `src/audio` | `CemuAudio` | `IAudioAPI`, `IAudioInputAPI`, Cubeb, XAudio2/2.7, DirectSound |
| `src/imgui` | `imguiImpl` | ImGui backends (vulkan/opengl/metal copies) + `imgui_extension.cpp` (fonts, input feed) |
| `src/resource` | `CemuResource` | Embedded font assets (`embedded/fontawesome.S` uses `.incbin`), `CafeDefaultFont.cpp`, icons |
| `src/gui/interface` | `CemuGui` (INTERFACE) | **`WindowSystem.h`**: the only core→GUI contract |
| `src/gui/wxgui` | `CemuWxGui` | Whole wx app: `CemuApp`, `MainWindow`, `PadViewFrame`, canvases, settings dialogs, game list, title manager, debugger UI, `wxWindowSystem.cpp` (352 lines, implements `WindowSystem`) |
| `src/main.cpp`, `src/mainLLE.cpp` | `CemuBin` | Entry points. `CemuCommonInit()` lives in `main.cpp:117-161`. |

Note: `CemuCafe`, `CemuComponents`, `CemuConfig`, `CemuInput`, `CemuAudio` and `imguiImpl` all `target_link_libraries(... CemuGui)`, but they only use its include dir (`interface/`) [V].

### 2.2 The `WindowSystem` contract (`src/gui/interface/WindowSystem.h`) [V]
- `struct WindowHandleInfo { enum Backend {X11, Wayland, Cocoa, Windows} backend; void* display; void* surface; }`. **A PS5/Display backend enum value is needed** [R].
- `struct WindowInfo` (atomics): app_active, width/height, phys_width/height, dpi_scale, pad_open, pad sizes, pad_maximized…, is_fullscreen, debugger_focused, key state map; handles `window_main`, `window_pad`, `canvas_main`, `canvas_pad`.
- Functions: `ShowErrorDialog`, `Create`, `GetWindowInfo`, `UpdateWindowTitles`, `GetWindowSize/PadWindowSize/WindowPhysSize/PadWindowPhysSize`, `GetWindowDPIScale/GetPadDPIScale`, `IsPadWindowOpen`, `IsKeyDown(uint32)/IsKeyDown(PlatformKeyCodes)`, `GetKeyCodeName`, `InputConfigWindowHasFocus`, `NotifyGameLoaded/NotifyGameExited`, `RefreshGameList`, `IsFullScreen`, `CaptureInput`.

**Where the core calls into it** [V, from grep over non-gui code]:
| Caller | Call | Purpose |
|---|---|---|
| `main.cpp:238/253/273`, `mainLLE.cpp:39` | `Create()` | Hands control to the GUI (the wx main loop). |
| `CafeSystem.cpp` (`cemu_initForGame`, `LaunchForegroundTitle`, `PrepareExecutable`) | `UpdateWindowTitles`, `NotifyGameLoaded`, `ShowErrorDialog` | Status, errors |
| `MMU.cpp` (`memory_init`, `MMURange::mapMem`) | `ShowErrorDialog` | Fatal: "Unable to reserve 4GB of memory" |
| `KeyCache.cpp:78`, `GraphicPack2Patches.cpp` | `ShowErrorDialog` | keys.txt / graphic-pack errors |
| `LatteThread.cpp:119`, `LatteRenderTarget.cpp`, `LatteOverlay.cpp`, `LatteShaderCache.cpp`, `Renderer.cpp`, `OpenGLRenderer.cpp` | `GetWindowPhysSize`, `GetPadWindowPhysSize`, `IsPadWindowOpen`, `GetPadDPIScale`, `IsKeyDown(TAB/LCONTROL)` | Output scaling and TV/DRC swap |
| `VulkanRenderer.cpp`, `SwapchainInfoVk.cpp`, `VsyncDriver.cpp` | `GetWindowInfo().window_main/canvas_main/canvas_pad` | **Surface creation** |
| `LattePerformanceMonitor.cpp` | `UpdateWindowTitles(fps)` | FPS display |
| `vpad.cpp`, `padscore.cpp` | `InputConfigWindowHasFocus` | Suppress input while configuring |
| `input/api/Controller.cpp` | `CaptureInput` | Hotkey capture |
| `input/emulated/VPADController.cpp` | `GetWindowPhysSize/GetPadWindowPhysSize` | Mouse→touch mapping |
| `input/api/Keyboard/KeyboardController.cpp` | key states, `GetKeyCodeName` | Keyboard provider |
| `imgui/imgui_extension.cpp:129` | `GetWindowInfo` | ImGui key and mouse feed |
| `Cemu/Tools/DownloadManager` | `RefreshGameList` | After an online title install |

Other core callback hooks have defaults [V]: `CafeSystem::SystemImplementation` (`CafeRecreateCanvas`, `CafePPCProcessExit`; set by `MainWindow` via `SetImplementation`), `DebuggerCallbacks`/`DebuggerDispatcher` (`Debugger.h:18-86`, default no-op), `LoggingCallbacks` (`CemuLogging.h:131`), `Renderer::RequestScreenshot(ScreenshotSaveFunction)`.

### 2.3 Is there a headless or non-wx path? [V]
**No.** Upstream has only `wxgui`. `ENABLE_WXWIDGETS` exists, but BUILD.md marks it "Currently required" and an OFF build will not link (missing `WindowSystem::*`). The separation (#1633) gives a clean seam, but nobody upstream has implemented a second frontend. Fork remotes present in the clone (`libretro/*`, `ssimco/android*`, `melted/android-port`, `nx/main`, `ext/*`) are covered by the forks report.

### 2.4 Startup trace (wx path) and the minimum a frontend must do [V]
```
main()                                  src/main.cpp:260
 ├─ (Linux) CEMU_DETECT_RADV child → BreathOfTheWildChildProcessMain (VulkanRenderer.cpp:393)
 ├─ XInitThreads()  (Linux||BSD)        main.cpp:267-269   ← must go for PS5
 ├─ LaunchSettings::HandleCommandline   config/LaunchSettings.cpp (boost::program_options)
 └─ WindowSystem::Create()  → wx main loop → CemuApp::OnInit (gui/wxgui/CemuApp.cpp:264)
      ├─ DeterminePaths → ActiveSettings::SetPaths(portable, exe, user_data, config, cache, data)
      ├─ CreateDefaultCemuFiles  (controllerProfiles/, memorySearcher/)      CemuApp.cpp:636
      ├─ GetConfigHandle().SetFilename(config/settings.xml); NetworkConfig::LoadOnce; Load
      ├─ SetTranslationCallback (wx gettext)
      ├─ InitializeNewMLCOrFail / InitializeExistingMLCOrFail → CreateDefaultMLCFiles (CemuApp.cpp:560)
      │     creates mlc/{sys,usr}, usr/title/{00050000,0005000c,0005000e},
      │     Mii Maker save dirs, sys/title/0005001b/1005c000/content/{language,country}.txt
      ├─ ActiveSettings::Init()   (loads certs for online)
      ├─ LatteOverlay_init()
      ├─ CemuCommonInit()                                    main.cpp:117
      │     AES128_init; PPCTimer_init (RDTSC calibration thread, ~3 s); ExceptionHandler_Init;
      │     config Load; async{IAudioAPI::InitializeStatic, IAudioInputAPI::InitializeStatic};
      │     async{GraphicPack2::LoadAll}; InputManager::instance().load();
      │     CafeSystem::Initialize();          (CafeSystem.cpp:610)
      │        fsc_init; memory_init (4 GiB reserve); PPCCore_init; RPLLoader_InitState;
      │        rplSymbolStorage_init; IOSU modules SystemLaunch (kernel, acp, fpd, pdm, ccr_nfc, boss);
      │        iosuCrypto_init; fsa::Initialize; iosuIoctl_init; act; mcp; acp; nim; odm; HW_SI::Initialize
      │     CafeTitleList::Initialize(user_data/title_list_cache.xml) + AddScanPath(game_paths) + SetMLCPath + Refresh
      │     CafeSaveList::Initialize/SetMLCPath/Refresh
      ├─ InitializeGlobalVulkan()   (dlopen libvulkan)
      └─ new MainWindow …
User picks a game → MainWindow::FileLoad (MainWindow.cpp:496-623)
      ├─ TitleInfo(launchPath); CafeTitleList::AddTitleFromPath; FindBaseTitleId
      ├─ CafeSystem::PrepareForegroundTitle(baseTitleId)          CafeSystem.cpp:892
      │     WaitForMandatoryScan; MountBaseDirectories (/vol/storage_mlc01, /cemuBossStorage);
      │     LoadAndMountForegroundTitle (base→/vol/content + /internal/current_title/code,
      │        update at FSC_PRIORITY_PATCH, first AOC → /vol/aoc<id>); gameProfile_load;
      │     SetupMemorySpace (memory_mapForCurrentTitle + LoadSharedData fonts); PPCRecompiler_init;
      │     PrepareExecutable (cos.xml argstr); InitVirtualMlcStorage; MountExtras
      │   (or PrepareForegroundTitleFromStandaloneRPX for bare .rpx/.elf)
      ├─ CreateCanvas()  → VulkanCanvas ctor: fill WindowInfo.canvas_main;
      │     g_renderer = std::make_unique<VulkanRenderer>(); InitializeSurface(size, true)   (VulkanCanvas.cpp:20-38)
      └─ CafeSystem::LaunchForegroundTitle()                      CafeSystem.cpp:977
            PPCTimer_waitForInit; sSystemRunning=true; NotifyGameLoaded; detached thread _LaunchTitleThread:
              IOSU modules TitleStart; cemu_initForGame (CafeSystem.cpp:366):
                 log file; InputManager apply profile; PPCTimer_start; RPLLoader_LoadCoreinit; LoadMainExecutable;
                 RPLLoader_UpdateDependencies/Link; GamePatch_scan; Latte_Start (GPU thread → g_renderer->Initialize,
                 LatteShaderCache_Load, sets g_isGPUInitFinished); GraphicPack2::ActivateForCurrentTitle;
                 RPLLoader_CallCoreinitEntrypoint; snd_core::AXOut_init
              coreinit::OSSchedulerBegin(3 or 1)   (multi-core recompiler → 3 host threads)
```
**What a minimal PS5 frontend has to supply** [R, derived from the trace above]:
1. `main()` (no X11, no SDL), paths through `ActiveSettings::SetPaths`, the steps of `CreateDefaultCemuFiles` and `CreateDefaultMLCFiles` (currently wx-class statics; move them to non-GUI code), config load, `ActiveSettings::Init`, `LatteOverlay_init`, `CemuCommonInit`.
2. Vulkan instance/device bring-up equivalent to `InitializeGlobalVulkan` + `VulkanRenderer` construction + `InitializeSurface(size, true)`, with a display surface (the PS5 equivalent of the wx canvas).
3. A `WindowSystem` implementation (`PS5WindowSystem.cpp`): fixed output size (e.g. 1920×1080 or 3840×2160), `pad_open=false`, `ShowErrorDialog` → on-screen/ImGui + log, `IsKeyDown` → false, `Create()` → the frontend's own loop.
4. `CafeSystem::SetImplementation` for process exit / canvas recreation.
5. Title selection (CafeTitleList is UI-agnostic) → `PrepareForegroundTitle` → `LaunchForegroundTitle`. Shutdown: `CafeSystem::ShutdownTitle()` (`CafeSystem.cpp:1129`), then `CafeSystem::Shutdown()`.

---

## 3. Platform abstraction

### 3.1 OS split [V]
- Macros: `BOOST_OS_WINDOWS/LINUX/MACOS/BSD` from `<boost/predef.h>` (precompiled.h:71). `BOOST_OS_UNIX` appears in 16 places.
- BSD branches (all FreeBSD-relevant): `Common/platform.h` (`<endian.h>`, **plus X11 headers**), `precompiled.h` byteswaps `bswap16/32/64` and the `CLOCK_MONOTONIC` steady clock, `MMU.h:189` `CPU_swapEndian*`, `Common/unix/platform.cpp` `GetTickCount`, `HighResolutionTimer.cpp` (CLOCK_MONOTONIC + `clock_getres`), `VulkanAPI.cpp:6,149` (dlopen libvulkan.so), `VulkanAPI.h:133`, `VulkanRenderer.cpp/.h` (X11/Wayland surface paths), `coreinit_MCP.cpp:479`, `LatteAddrLib_Coord.cpp:10`, `nsyshid/BackendLibusb.h`, `main.cpp:43,267`, `CafeSystem.cpp:74-75` (`sysctlbyname("hw.physmem")`).
- Linux-only paths, inactive on BSD [V]: `CLOCK_MONOTONIC_RAW`, `gettid`/`prctl` (GDB stub, `coreinit_Thread.cpp:1363-1376`), ptrace HW breakpoints (`GDBBreakpoints.cpp:5`, `ARCH_X86_64 && BOOST_OS_LINUX`), `getifaddrs` (`nn_ac.cpp`, otherwise a fallback IP), the one-title RADV/LLVM child-process workaround (`VulkanRenderer.cpp:389-480`, `execl("/proc/self/exe")`), `ELFSymbolTable` (`/proc/self/exe`; CMake `if(LINUX)`), `REG_RIP` in the crash handler.
- `SystemInfoLinux.cpp` (reads `/proc/self/statm` and `/proc/stat`) is compiled for **all non-Apple Unix**, including BSD (`util/CMakeLists.txt:80-84`). On PS5 it compiles, but the overlay CPU/RAM stats will read nothing [V/I].

### 3.2 Memory mapping: `util/MemMapper` [V]
- `MemMapperUnix.cpp`: `ReserveMemory` = `mmap(base, size, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS)`. `AllocateMemory(fromReservation)` = `mprotect` (page-aligned). Otherwise `mmap` with RW / RWX / R. `FreeMemory` = `mprotect PROT_NONE` or `munmap`. RWX is used only by the JIT code allocator (`BackendX64.cpp:1353`, 4 MiB chunks).
- The page size comes from `getpagesize()`. `coreinit_MemoryMapping.cpp:33` exposes it to guest OSMemoryMapping (it is assumed to divide the guest's 128 KiB/4 KiB granularity) [I: should be 4 KiB or 16 KiB on PS5].

### 3.3 Exception handling [V]
`Common/ExceptionHandler/ExceptionHandler_posix.cpp`: `sigaction` for SIGINT/SIGTERM (graceful) and SIGABRT/BUS/FPE/ILL/IOT/QUIT/SEGV/SYS/TRAP. It writes a crash log with `backtrace()`/`backtrace_symbols()` from `<execinfo.h>` and demangles them. **Signals are not used for fastmem or guest memory faults** (guest memory is a flat 4 GiB map), so the PS5 port only needs a crash logger [V]. For the PS5, the handler should write a detailed boot/crash log [R].

### 3.4 Threads [V]
- Naming: `SetThreadName` (`util/helpers/helpers.cpp:116-153`) → `pthread_setname_np(pthread_self(), name≤15)` on non-mac Unix. FreeBSD has `pthread_setname_np` since 12.x [I].
- **No host affinity or priority calls** outside Metal (`RendererShaderMtl.cpp:44`) and Windows (`SetPriorityClass` in `WindowsInitCwd`). The core never pins threads [V]. On PS5, pinning the 3 PPC core threads, the Latte thread and the audio thread to distinct Zen 2 cores is a PS5-side addition [R].
- Thread inventory (non-GUI) [V]: OSSched[core=0..2] (`coreinit_Thread.cpp:1397-1414`), LatteThread (`LatteThread.cpp:226`), Vulkan pipeline compile threads (`VulkanPipelineCompiler.cpp:1097`), shader compile threads (`RendererShaderVk.cpp:188`), pipeline stable-cache worker/compiler (`VulkanPipelineStableCache.cpp:56,320`), pipeline-cache save thread (`VulkanRenderer.cpp:2474`), VsyncDriver thread (`VsyncDriver.cpp:38`), boot sound thread (`LatteShaderCache.cpp:181`), InputManager update thread (`InputManager.cpp:68`), title/save list workers (`TitleList.cpp:180`, `SaveList.cpp`), PPCTimer calibration, PPCRecompiler worker (`PPCRecompiler.cpp:50`), logging thread (`CemuLogging.cpp`), FileCache, IOSU service threads (`iosu_nn_service.cpp`, `iosu_mcp.cpp`, `iosu_nim.cpp`, fsa/act…), nsyshid (9 sites), nex/olv online threads.

### 3.5 Fibers: how PPC threads run [V]
- `coreinit_Thread.cpp`: each guest `OSThread_t` gets an `OSHostThread` holding a `Fiber m_fiber` (`:79-93`, map `s_threadToFiber`). Each host scheduler thread converts itself with `Fiber::PrepareCurrentThread()`, creates an idle fiber `__OSThreadCoreIdle`, and switches to it (`:1378-1384`). Context switches between guest threads are `Fiber::Switch` (`__OSSwitchToThreadFiber :1027-1034`, `__OSThreadSwitchToNext :1248-1293`). The thread quantum is `ppcThreadQuantum` cycles (`:1139-1151`).
- `util/Fiber/FiberUnix.cpp`: **`ucontext`** (`getcontext`, `makecontext(ctx, entry, 1, userParam)`, `swapcontext`), 2 MiB `malloc` stack, `thread_local Fiber* sCurrentFiber`, seq_cst fences around the switch. Windows uses native Fibers (`FiberWin.cpp`).
- **`ucontext` is therefore mandatory** unless `FiberUnix.cpp` is replaced. It has 4 functions and 1 class, so it is easy to swap for a hand-written x86-64 SysV context switch (save rbx, rbp, r12–r15, rsp, MXCSR, x87 CW) [R]. FreeBSD's libc `swapcontext` is a syscall-based `sigprocmask` + context restore [I]. On PS5, whether `ucontext` exists in the PayloadSDK libc must be checked; even if it does, a custom switch removes a syscall from every guest thread switch [R].

### 3.6 Timers [V]
`PPCTimer` (`HW/Espresso/PPCTimer.cpp`) calibrates **RDTSC** on an async thread for about 3 s (`main.cpp:123-125`) and `PPCTimer_waitForInit` blocks the title launch until it finishes. `HighResolutionTimer` uses `clock_gettime(CLOCK_MONOTONIC)` on BSD. `now_cached()` (precompiled.h) uses a steady clock. Zen 2 has an invariant TSC [I].

### 3.7 Filesystem [V]
`std::filesystem` is used everywhere (`namespace fs = std::filesystem`, precompiled.h:76). `boost::filesystem` is **not** used in code. Wide strings with `boost::nowide` and `_pathToUtf8`/`_utf8ToPath` helpers are used. `Common/unix/FileStream_unix.cpp` implements **case-insensitive path resolution** (refined in April 2026, commits `fd1a1d16`, `72b5740e`, `a1d47c37`). This matters for Wii U titles on case-sensitive PS5 file systems. libc++'s `<filesystem>` must be available in the PS5 toolchain [I].

### 3.8 Dynamic loading [V]
Unix `dlopen`/`dlsym` appear only in `VulkanAPI.cpp` (`dlopen_vulkan_loader`, the `VKFUNC` macro in `VulkanAPI.h:30`) and `OpenGLRenderer.cpp`. With `VK_NO_PROTOTYPES`, every Vulkan entry point is a global function pointer filled through `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr`. For a static RADV, the `dlopen`/`dlsym` bootstrap can be replaced with the driver's exported `vkGetInstanceProcAddr` (or `vk_icdGetInstanceProcAddr`) [R].

---

## 4. Memory model [V]
- `memory_init()` (`Cafe/HW/MMU/MMU.cpp:129`): `memory_base = MemMapper::ReserveMemory(nullptr, 0x100000000)`, a **4 GiB contiguous PROT_NONE reservation at an OS-chosen address**. Guest address `X` maps to host `memory_base + X` (`memory_getPointerFromVirtualOffset`, `MMU.cpp:297`). Only ranges flagged `FLAG_MAP_EARLY` are committed at init.
- `MMURange` table (`MMU.cpp:110-126`):

| Range | Base | Size | Notes |
|---|---|---|---|
| CODE_LOW0 | 0x00010000 | 0xF0000 | Cemuhook code cave |
| TRAMPOLINE_AREA | 0x00E00000 | 2 MiB | Imports/trampolines |
| CODECAVE | 0x01800000 | 4 MiB | Graphic-pack patches |
| TEXT_AREA | 0x02000000 | 0x0C000000 | RPL text |
| CEMU_AREA | 0x0E000000 | 28 MiB | Early |
| IOSU_AREA | 0x0FC00000 | 4 MiB | Early |
| **MEM2** | 0x10000000 | 1 GiB | Main RAM. Graphic packs may extend it (`memory_mapForCurrentTitle`). |
| OVERLAY_AREA | 0xA0000000 | 448 MiB | Optional, on request |
| FGBUCKET | 0xE0000000 | 64 MiB | |
| TILINGAPERTURE | 0xE8000000 | 32 MiB | |
| **MEM1** | 0xF4000000 | 32 MiB | |
| RPLLOADER | 0xF6000000 | 32 MiB | |
| SHARED_AREA | 0xF8000000 | 32 MiB | Early; shared fonts |
| CORE0..2_LC | 0xFFC00000/… | 20 KiB each | Locked cache |
| HIGHMEM | 0xFFFFF000 | 4 KiB | |

- Committed guest RAM is about 1.2–1.7 GiB per title (MEM2 1 GiB, plus the others), more with the overlay area or graphic-pack extensions [V from sizes; actual RSS is I]. The ELF arena for homebrew is at 0x00800000 (`memory_enableHBLELFCodeArea`).
- Other large reservations [V]: the PPC recompiler's `PPCRecompilerInstanceData_t` (`ppcRecompilerDirectJumpTable[0x10000000/4]` × 8 B ≈ **512 MiB reserved**, committed in blocks; `PPCRecompiler.cpp:518,687`), JIT code in 4 MiB RWX blocks, and 2 MiB fiber stacks per guest thread.
- Big-endian access: `betype<T>` (`Common/betype.h`, `uint32be` etc.), `MEMPTR<T>`, `memory_readU32`/`memory_writeU32`, `_swapEndian*` / `CPU_swapEndian*` built on `bswap*`. On FreeBSD these come from `<sys/endian.h>`/`<endian.h>` [V].
- Address-space budget on PS5 [I]: about 4.6 GiB of VA plus Vulkan buffer caches (`LatteBufferCache_init(164 MiB)`, `LatteThread.cpp:127`). Total committed memory is the real constraint. Whether the PS5 kernel honours a 4 GiB `PROT_NONE` reservation without committing it needs a hardware test.

---

## 5. Cafe OS HLE, IOSU, file systems, titles

### 5.1 HLE modules [V] (`Cafe/OS/RPL/COSModule.cpp:53-…` `GetCOSModules`)
coreinit, zlib (zlib125), GX2, dmae, padscore, vpad, snd_core (+sndcore2), snd_user (+snduser2), mic, nn_erreula, nn_act, nn_acp, nn_ac, nn_ec, nn_boss, nn_nfp, nn_uds, nn_nim, nn_ndm, nn_spm, nn_save, nn_sl, nsysnet, nn_fp, nn_olv, nn_idbe, nlibnss, nlibcurl, sysapp, nsyshid, nsyskbd, swkbd, camera, proc_ui, avm, drmapp, TCL, nn_cmpt, nn_ccr, nn_temp, nn_aoc, nn_pdm, H264 (h264_avc), ntag, nfc. (Directories also include nn_client_service.h, nn_common.h, nn_ec, nn_fp, nn_idbe…)
- Real RPLs can optionally be loaded from `user_data/cafeLibs/<name>.rpl` when the game profile `loadSharedLibraries` is set (`rpl.cpp:1970-1986`). `snd_user.rpl`/`snduser2.rpl` are recommended for accuracy in some games (`snd_user.cpp:1225`). Otherwise HLE is used [V].
- `GamePatch_scan()` patches known guest functions or bugs (`CafeSystem.cpp:408`). `IdentifyTitle()` sets per-title compatibility workarounds (`CafeSystem.cpp:705-758`) [V].

### 5.2 Scheduler [V]
`coreinit::OSSchedulerBegin(n)`: 3 host threads for `CPUMode::MulticoreRecompiler` (or forced multicore interpreter), otherwise 1 (`CafeSystem.cpp:965-975` `_LaunchTitleThread`, `coreinit_Thread.cpp:1397`). The guest-visible core count is always 3 (OSGetCoreCount); in single-core mode all three cores are time-sliced on one host thread [V/I]. `__OSCheckSystemEvents` (`coreinit_Thread.cpp:1200-1208`) runs AX updates, alarms and NFP from the scheduler loop.

### 5.3 RPL loader [V]
`Cafe/OS/RPL/rpl.cpp` (refactored 2026-09-04, `a81a28cc`; load order improved in July 2026). `RPLLoader_LoadCoreinit`, `LoadMainExecutable`, `RPLLoader_UpdateDependencies`, `RPLLoader_Link`, `RPLLoader_CallCoreinitEntrypoint`. Symbols are stored in `rpl_symbol_storage`.

### 5.4 IOSU [V]
`Cafe/IOSU/`:
- `kernel/` (IPC dispatcher)
- `fsa/` (file system service over fsc)
- `ODM/`, `PDM/` (play stats)
- `ccr_nfc/`
- `nn/` (`iosu_nn_service`, `boss/`)
- `legacy/`: acp, act (accounts), crypto (otp/seeprom/certs), fpd (friends), ioctl, mcp (title management), nim

Init order is listed in `CafeSystem::Initialize` (`CafeSystem.cpp:629-647`), using both the new `IOSUModule` list and the legacy manual inits.

### 5.5 File system (fsc) [V]
`Cafe/Filesystem/fsc.cpp` is a virtual FS with priority layers (`FSC_PRIORITY_BASE`, `FSC_PRIORITY_PATCH`, plus graphic-pack redirect priority). Devices:
- `fscDeviceHostFS` (host directories)
- `fscDeviceWud` (FST volumes from WUD/WUX or NUS .app files, `FST/FST.cpp`)
- `fscDeviceWua` (ZArchive `.wua`)
- `fscDeviceWuhb` (homebrew bundles, `WUHB/`)
- `fscDeviceRedirect` (graphic-pack file replacement, `GraphicPack2.cpp:916-951`)

`TitleInfo::TitleDataFormat` (`TitleList/TitleInfo.h:136`): HOST_FS (extracted code/content/meta), WUD (wud/wux), WIIU_ARCHIVE (wua), NUS (`.app` + `title.tik` + `title.tmd`), WUHB. Standard mounts: `/vol/content`, `/internal/current_title/code/`, `/vol/aoc<titleid>`, `/vol/storage_mlc01/` (→ mlc root), `/cemuBossStorage/`, plus CLI `--cos-mounts`.

### 5.6 MLC layout [V]
The default MLC is `user_data/mlc01` (ActiveSettings); it can be changed in settings.xml or with `--mlc`. Paths seen:
- `usr/title/{00050000,0005000c,0005000e}`: installed base / DLC / update
- `usr/save/<hi>/<lo>/user/<persistentId>` and `…/meta/{meta.xml,saveinfo.xml,iconTex.tga}`: saves (+ `common`)
- `usr/save/system/act/<persisid>/account.dat`, `usr/save/system/act/persisid.dat`: accounts. Default account 80000001 (`Account.cpp:177-419`).
- `usr/boss/…`: SpotPass
- `usr/packages/title/`, `usr/save/system/nim/nup/`
- `sys/title/0005001b/1005c000/content/{language,country}.txt`: written by `CreateDefaultMLCFiles`
- `sys/title/0005001b/10042400/content/Cafe*.ttf`: optional real system fonts
- `sys/title/0005001b/10054000/content/*`: Account/OTP-related online files (`Account.cpp:444`)

### 5.7 Title list, saves, game-list cache [V]
`CafeTitleList` (`TitleList/TitleList.cpp`) scans configured `game_paths` plus MLC on a worker thread and caches results in `user_data/title_list_cache.xml`. `GameInfo2` groups base, update and AOC by title ID. `CafeSaveList` scans saves. Both are UI-agnostic and usable from any frontend.

### 5.8 Updates and DLC [V]
Updates and DLC are picked up from game paths or MLC in any supported format and mounted over the base at PATCH priority (`LoadAndMountForegroundTitle`, `CafeSystem.cpp:760-845`). **Only the first AOC title is mounted** ("todo - support for multi-title AOC"). Installing NUS packages into the MLC is a wx-only feature (`GameUpdateWindow`, `TitleManager`). With the PS5 frontend, users can place updates and DLC as extracted folders or WUA, and no install step is needed [V/R].

### 5.9 Networking [V]
- `nsysnet` maps guest BSD sockets to host sockets (`Common/socket.h`, `<sys/socket.h>`, `<netinet/tcp.h>`).
- `nlibcurl` wraps host libcurl (reworked October 2026).
- Online: `Cemu/napi` (Nintendo/Pretendo account and ECS APIs), `Cemu/nex` (PRUDP friends), `nn_olv` (Miiverse; uses `resources/miiverse/OfflineDB.zar` offline), IOSU boss. `config/NetworkSettings` selects Nintendo / Pretendo / Custom (`network_services.xml`).

None of this is needed to boot. The sockets must compile (nsysnet is always built) [V].

### 5.10 Needed for boot vs optional (summary) [V/I]
- **Needed:** fsc + HostFS/WUD/WUA devices, title list, coreinit/GX2/vpad/snd_core/… HLE, IOSU fsa/act/mcp/acp, MLC with default dirs and account, renderer, the 3 s PPCTimer calibration, glslang, OpenSSL hashing.
- **Optional:** curl, online services, nsyshid/USB, nex, Discord, GDB stub, debugger UI, OTP/SEEPROM, cafeLibs.

---

## 6. Keys and system files [V]
- **keys.txt** (`user_data/keys.txt`, `Filesystem/FST/KeyCache.cpp:63-111`) holds disc keys for **WUD/WUX** only. `FSTVolume::FindDiscKey` (`FST.cpp:195-226`) tries every key against the header, then a `<file>.key` next to the image (added in June 2026, #1961). If keys.txt is missing, Cemu creates it and calls `ShowErrorDialog(KEYS_TXT_CREATION)` on failure.
- **NUS** (`title.tmd` + `title.tik` + `.app`): the title key is decrypted from the ticket with the **hard-coded Wii U common key** (`Cemu/ncrypto/ncrypto.cpp:342`), so no user keys are needed. A missing `title.tik` gives `InvalidReason::NO_TITLE_TIK`.
- **WUA** (ZArchive) and **extracted** (code/content/meta) titles are decrypted and need no keys. A bare RPX/ELF boots in "standalone" mode with a hash-derived placeholder title ID (`PrepareForegroundTitleFromStandaloneRPX`).
- **OTP/SEEPROM** (`user_data/otp.bin` 1024 B, `seeprom.bin` 512 B; `iosu_crypto.cpp:557-590`, `Account.cpp:426-434`) are used for online and device certs only. The log message is "No otp.bin found. Online mode cannot be used".
- **Fonts:** Cemu **bundles** OFL Noto-based replacements as `data/resources/sharedFonts/Cafe{Cn,Kr,Std,Tw}.ttf`. It prefers real dumps in `mlc/sys/title/0005001b/10042400/content/` and falls back to `user_data/shareddata.bin` (`CafeSystem.cpp:286-360`). The overlay/ImGui font is embedded (`resource/CafeDefaultFont.cpp`, `fontawesome.S`).
- **System MLC titles:** none are required for boot. Optional: lang/country files (auto-generated), Mii data, cafeLibs RPLs, and system applets. Applet titles (e.g. Mii Maker, sysapp jumps) need the real titles [I: `sysapp`/`coreinit_Misc.cpp:699-707` supports launching another title via `PrepareForegroundTitle`].
- **Minimum to boot a commercial title [V/I]:** the Cemu binary + `resources/` (sharedFonts, gameProfiles/default) + a writable user-data dir + an extracted/WUA/NUS title (or a WUD with keys.txt). No BIOS or firmware.

---

## 7. Audio [V]
- `src/audio/IAudioAPI.h`: an abstract class with `GetType`, `NeedAdditionalBlocks()`, `FeedBlock(sint16*)`, `Play()`, `Stop()`, optional `SetVolume`. Static `InitializeStatic`, `IsAudioAPIAvailable`, `CreateDevice(api, desc, rate, ch, samplesPerBlock, bits)`, `GetDevices(api)`. Enum `AudioAPI {DirectSound, XAudio27, XAudio2, Cubeb}`. `kBlockCount = 24`. `AudioType {TV, Gamepad, Portal}`. Globals `g_tvAudio`, `g_padAudio`, `g_portalAudio` sit behind `g_audioMutex`. `IAudioInputAPI` is the microphone equivalent.
- **Mixing and pushing:** `snd_core` (AX) mixes voices into TV (up to 6 ch) and DRC (up to 4 ch) buffers. `AXOut_update()` (`ax_out.cpp:479-533`) is called from the PPC scheduler's `__OSCheckSystemEvents` about every 3 ms (2.9 ms when the backend needs blocks; 1.7 ms minimum; skips ahead if more than `kBlockCount*3/4*12` ms behind). It queues an AX frame. `AXOut_SubmitTVFrame`/`SubmitDRCFrame` gather `AX_FRAMES_PER_GROUP = 4` frames of 144 samples (48 kHz × 3 ms), i.e. **576-sample (12 ms) blocks of S16**, and call `FeedBlock`.
- **Latency:** `audio_delay` (default 2 blocks, about 24 ms) via `GetAudioDelay()`. Cubeb's `NeedAdditionalBlocks` = buffer < delay × blockBytes; its buffer capacity is 24 blocks (`CubebAPI.cpp:94-129`). Cubeb is pull-based (`data_cb` drains a mutex-protected byte vector).
- **GamePad audio** is a **separate device** (`g_padAudio`, config `pad_device`, `pad_channels`, `pad_volume`). If the device string is empty, `CreateDeviceFromConfig` returns null and DRC audio is dropped (`IAudioAPI.cpp:114-116`). On PS5, either mix DRC into TV or route it to the DualSense speaker [R].
- **What a new backend needs [V]:** a subclass implementing the 5 virtuals, a new `AudioAPI` enum value, cases in `IAudioAPI::CreateDevice`, `GetDevices` and `InitializeStatic` (`s_availableApis`), and a `DeviceDescription` subclass with `GetIdentifier()`. `FeedBlock` is called from a PPC scheduler thread and must never block for long [V/R].

---

## 8. Input [V]
- **InputManager** (`src/input/InputManager.{h,cpp}`) is a singleton. It creates providers at construction (`:29-64` `create_provider<Keyboard/SDL/XInput/DirectInput/DSU/GameCube/Wiimote>`), loads `config/controllerProfiles/controller{N}.xml`, holds up to `kMaxController` emulated controllers, and runs an update thread (`:68, :730`). It also stores the mouse/touch state `m_main_mouse`, `m_pad_mouse`, `m_main_touch`, `m_pad_touch`, which **only wx fills** (`MainWindow.cpp`, `PadViewFrame.cpp`).
- **API backends** (`api/InputAPI.h` enum): Keyboard, SDLController, XInput, DirectInput, DSUClient, GameCube (libusb adapter), Wiimote (hidapi/bluez), WGIGamepad/WGIRawController (enum only).
- **Emulated controllers** (`emulated/`): VPADController (GamePad), ProController, ClassicController, WiimoteController (WPAD) on the `EmulatedController` base.
- **Backend interface:**
  - `ControllerProviderBase` (`api/ControllerProvider.h`): `api()`, `get_controllers()` (enumeration), optional settings via `ControllerProvider<TSettings>`.
  - `ControllerBase` (`api/Controller.h:88-131`): `api_name()`, `api()`, `update()`, `connect()`, `is_connected()`, `has_battery/has_low_battery`, `raw_state()` → `ControllerState` (buttons bitset + axes + triggers), `has_axis`, **`has_motion()/get_motion_sample()`**, **`has_position()/get_position()/get_prev_position()/GetPositionVisibility()`** (pointer/touch), **`has_rumble()/start_rumble()/stop_rumble()`**, `get_button_name`, `save/load(pugi::xml_node)`. The `Controller<TProvider>` template supplies the provider.
  - Adding an API: an `InputAPI::Type` value + to/from_string, cases in `ControllerFactory::create_controller` / `create_controller_provider` (`ControllerFactory.cpp:31-176`), and `create_provider<…>()` in InputManager.
- **Motion:** SDL reads `SDL_SENSOR_ACCEL/GYRO` (`SDLController.cpp:83-86`, events in `SDLControllerProvider.cpp:210-240`). DSU feeds `MotionSample`. `motion/Mahony.h` does sensor fusion.
- **Touch for the DRC** (`VPADController::update_touch`, `VPADController.cpp:187-235`): if a source controller `has_position()`, `get_position()` (0..1) maps to TP coordinates (`x*3883+92`, `4095 - y*3694 - 254`). Otherwise the left mouse button on the pad window (or the main window while it shows the DRC) is used. **SDL gamepad touchpad events are received but not mapped** (`SDLControllerProvider.cpp:198-206`). A PS5 provider can expose the **DualSense touchpad through `has_position`/`get_position`** for a direct DRC touch mapping without any GUI [R].
- **Rumble:** `start_rumble/stop_rumble` with a strength setting (SDL implementation `SDLController.cpp:91-110`).
- **What a PS5 backend must implement [R]:** `PS5PadProvider : ControllerProvider<…>` (enumerate users/pads) and `PS5PadController : Controller<PS5PadProvider>` with `raw_state`, `has_motion/get_motion_sample` (DualSense IMU), `has_position/get_position` (touchpad), `has_rumble/start/stop_rumble`, `is_connected`. Then write default `controllerProfiles` mapping it to VPAD so that no wx input dialog is needed.

---

## 9. GamePad second screen [V]
- With wx, `PadViewFrame` (`gui/wxgui/PadViewFrame.cpp`) creates a second `VulkanCanvas(is_main_window=false)` → `VulkanRenderer::InitializeSurface(size, false)`. That gives a separate swapchain (`m_padSwapchainInfo`, `VulkanRenderer.h:430`, `SwapchainInfoVk.cpp:12` using `canvas_pad`). `StopUsingPadAndWait` runs on close.
- Per frame, `LatteRenderTarget.cpp:1011-1040` decides:
  - If the DRC target is presented and `g_renderer->IsPadWindowActive()`, copy it to the pad swapchain (`copyToBackbuffer(texView, true)`).
  - The main swapchain shows the TV, or the DRC when `showDRC = isDRCPrimary ^ altScreenRequested`.
  - `altScreenRequested` = TAB held (keyboard via `WindowSystem::IsKeyDown`) or the VPAD "screen" mapping held. `togglePressed` = Ctrl+TAB or the VPAD "screen toggle" mapping, which flips `LatteGPUState.isDRCPrimary`. The initial value comes from the game profile `StartWithGamepadView` (`ActiveSettings::DisplayDRCEnabled`, `CafeSystem.cpp:410`).
  - The OS-screen path does the same for `OSScreen` apps (`LatteThread.cpp:95-113`).
- **So a single-display "swap/hold to show GamePad" already works without wx, driven purely by controller mappings** [V]. **There is no built-in picture-in-picture or side-by-side composite** of TV + DRC on one swapchain [V by absence; `copyToBackbuffer` writes one view per swapchain]. A PS5 PiP/split layout needs a renderer change: a second `copyToBackbuffer` into a sub-rectangle of the main backbuffer, using the existing `LatteRenderTarget_getScreenImageArea` maths and output shaders (Vulkan report) [R]. The ImGui overlay can be drawn on either view (`LatteOverlay_render(pad_view)`).

---

## 10. Storage formats and locations; ImGui [V]
Base directories come from `ActiveSettings::SetPaths(isPortable, exe, user_data, config, cache, data)`, which the frontend sets.

| Item | Location | Format |
|---|---|---|
| Settings | `config/settings.xml` | tinyxml2 (`XMLConfig.h`, `CemuConfig.h`) |
| Network services | `config/network_services.xml` | XML |
| Controller profiles | `config/controllerProfiles/*.xml` | pugixml |
| Game profiles | `config/gameProfiles/<tid16>.ini`, falling back to `data/gameProfiles/default/<tid16>.ini` (`GameProfile.cpp:183-188`) | INI (IniParser) |
| Graphic packs | `user_data/graphicPacks/**/rules.txt` (+ patches, shaders, FS replacement via redirect) | Text |
| Shader cache (transferable) | `cache/shaderCache/transferable/<tid16>_shaders.bin`, `<tid16>_vkpipeline.bin` | `FileCache` container, magic `0x8371b696` V3, optional zlib per entry (`Cemu/FileCache/FileCache.cpp:82-136`) |
| Shader cache (precompiled) | `cache/shaderCache/precompiled/…` | |
| Vulkan driver pipeline cache | `cache/shaderCache/driver/vk/<tid16>.bin` (`VulkanRenderer.cpp:2362,2439`), saved by a background thread | |
| Title list cache | `user_data/title_list_cache.xml` | |
| Log | `user_data/log.txt` (`cemuLog_createLogFile` per title) | |
| Keys / OTP / SEEPROM | `user_data/keys.txt`, `otp.bin`, `seeprom.bin` | |
| Crash dumps | `user_data/crashdump` | |
| Real RPLs | `user_data/cafeLibs/` | |
| Debug dumps | `user_data/dump/…` (off by default) | |

NVMe-wear note for PS5 [R]: the recurring writers are the log, the pipeline-cache save thread, the transferable caches (append-only per new shader/pipeline), title_list_cache.xml and settings.xml. They should be pointed at the same storage as the games, and the pipeline-cache save frequency reviewed.

**ImGui** [V]:
- `imguiImpl` is built into CemuCafe. VulkanRenderer calls `ImguiInit` (`VulkanRenderer.cpp:1883`), `ImguiBegin` (→ `ImGui_UpdateWindowInformation`, `ImGui::NewFrame`) and `ImguiEnd` around overlay rendering (`:2095-2112`). Textures go through `ImGui_ImplVulkan_GenerateTexture`.
- `imgui_extension.cpp:126-…` feeds mouse position and buttons from `InputManager`, keyboard state from `WindowInfo`, and **already sets `ImGuiConfigFlags_NavEnableGamepad` with gamepad nav inputs from emulated controllers**.
- `LatteOverlay` (FPS/CPU/RAM stats, notifications) is the only current ImGui user. It is configured through `GetConfig()` overlay settings.
- This makes ImGui a natural host for a controller-driven PS5 frontend (game list from `CafeTitleList`, settings via `CemuConfig`) inside the existing Vulkan renderer. It needs a "menu" render pass before a title runs: `Latte_ThreadEntry` already loops `DrawEmptyFrame` until `IsTitleRunning()` (`LatteThread.cpp:162-170`), and `Renderer::ImguiBegin/End` can be driven there [R]. The imgui submodule version was not inspected (it was not fetched).

---

## 11. Recent upstream activity relevant to porting (Dec 2025 – Dec 2026) [V: `git log`]
335 commits since 2025-12-01 (Exzap 162, Crementif 53, goeiecool9999 29, …). Main lines:
- **Platform and build:**
  - Since 2025-07: wx isolation #1633 (`src/gui/interface/WindowSystem.h`) and BSD support #1632.
  - 2026-04: `ENABLE_LIBUSB` #1886.
  - 2026-05: working `ENABLE_OPENGL`/`ENABLE_VULKAN` #1887; `ENABLE_SDL` optional #1895; **SDL2 → SDL3** migration #1847 (SDL 3.4.10 in 2026-06).
  - 2026-06: fmt ≥ 12.1 #1953.
  - 2026-07: wxWidgets 3.3.3.
  - 2026-11: removed boost-asio/functional deps (`0bae1136`); include/PCH restructure (`222994b3`); `HAS_WIIMOTE` simplification; vcpkg update (`2dad042e`).
- **CLI and testing:** test-oriented CLI params #1959 (`--cos-mounts`, `--cos-argstr`, `--forward-console-logging`, `--force-interpreter`, `--force-multicore-interpreter`) and title return status (`CafeSystem::GetForegroundTitleReturnStatus`). These are useful for automated PS5 boot tests.
- **Recompiler** (JIT report): x64 entry speed-ups and XMM6–15 save (2026-10), many instruction and correctness fixes (stfs paths, division, range tracking for invalidation 2026-11), AArch64 backend maintenance, PEXT speed check in cpu_features.
- **Vulkan/Latte:** "Allow instance creation without geometry shaders + rect fallback" (`19d9784e`, 2026-11), `vertexPipelineStoresAndAtomics` optional, instance attribute divisor, experimental barrier skip, async pipeline compile race fix, single-title RADV→LLVM workaround (#1857/#1862, Linux only), fetch-shader invalidation (2026-12), texture readback work.
- **HLE accuracy:** sndcore/snduser mixing, coreinit alarms, nlibcurl rework, nsysnet blocking accept/select, RPL loader refactor, state reset on title start/stop (better relaunch without restart, which helps a console frontend), H264 robustness.
- **New backends:** Metal (macOS), mature and still getting fixes. No new GUI toolkit upstream. Fork remotes in the clone include libretro, Android and web-UI branches (forks report).

---

## 12. Recommended PS5 integration shape (non-binding, for the architecture review) [R]
1. Add a `PS5` (or `CEMU_PLATFORM_CONSOLE`) CMake mode: skip X11/GTK/Wayland, skip libzip/RapidJSON/PNG/Boost.filesystem in `find_package`, turn OFF wx/SDL/cubeb/OpenGL/libusb/hidapi/bluez/discord, and drop `VK_USE_PLATFORM_XLIB/XCB` in favour of `VK_KHR_display`.
2. Make small, upstreamable guards: `Common/platform.h` X11 includes, `main.cpp` `XInitThreads`, `SystemInfoLinux.cpp` selection, `VulkanAPI.cpp` loader bootstrap (static `vkGetInstanceProcAddr`), `WindowHandleInfo::Backend::Display`, and a `CreateFramebufferSurface` branch.
3. New frontend directory `src/gui/ps5/`:
   - `PS5WindowSystem.cpp` (implements `WindowSystem.h`)
   - `PS5App.cpp` (port of the non-wx parts of `CemuApp::OnInit` + `MainWindow::FileLoad`/`CreateCanvas`)
   - an ImGui game list / settings / pause menu
   - PS5 audio (`IAudioAPI`) and pad (`ControllerProvider`) backends
   - a boot log

   Move `CreateDefaultMLCFiles`/`CreateDefaultCemuFiles` out of `CemuApp` into non-GUI code so that both frontends share them.
4. Replace `FiberUnix.cpp` with an assembly context switch if PS5 `ucontext` is missing or slow. Keep the `Fiber` API unchanged.
5. Keep upstream subsystems (fsc, TitleList, HLE, IOSU, Latte) untouched. All PS5 changes sit at the seams listed above.

## Open questions (need PS5 SDK or hardware verification)
- Does the PS5 PayloadSDK toolchain define `__FreeBSD__` (so Boost.Predef sets `BOOST_OS_BSD`)? What are `CMAKE_SYSTEM_NAME` and `BSD` under the toolchain file?
- Availability in the PS5 libc: `getcontext/makecontext/swapcontext`, `execinfo`, `pthread_setname_np`, `std::filesystem`, sockets, `mmap(PROT_NONE)` 4 GiB reservations, `PROT_EXEC` (JIT).
- The licence of the ZArchive submodule (not fetched).
- Whether the imgui submodule version still supports the legacy `io.NavInputs` used in `imgui_extension.cpp`.
