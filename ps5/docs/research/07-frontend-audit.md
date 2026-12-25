# 07 — Cemu-PS5 launcher frontend: architecture audit (F-M0)

Date: 2026-12-21. Read-only audit.

- Base: `/home/user/cemu-ps5` at `a28721ae` (upstream base 2a7f632d + the M1 work in progress).
  `src/platform/ps5/` is untracked and was only read.
- Mockup: `/home/user/cemu-research/frontend/mockup.png`.
- Owner's logo: `/home/user/cemu-research/frontend/art/cemu-ps5-logo.png`.

Labels: **VERIFIED** = read in the cited source during this audit. **INFERRED** = follows from the cited source, but
not run here or on a console. **RECOMMENDATION** = proposed design. `src/...` paths are relative to
`/home/user/cemu-ps5`.

---

## 0. Summary of the recommended design

- **One renderer, one device at a time.** The launcher draws on the main thread, using Cemu's own `VulkanRenderer` and
  its ImGui context.
  - At Play, the launcher's renderer is shut down and destroyed. A new, title-aware `VulkanRenderer` is created after
    `PrepareForegroundTitle`, as wx does.
  - When the title stops, Latte destroys the game's renderer and the launcher creates its own again.
  - Two devices never exist at once.
  - Keeping one renderer for the whole process is **not** safe without patches, because the renderer is
    title-specific (§1.3).
- **Toolkit:** Dear ImGui, which Cemu already links, plus a small draw kit for shadows, glow and gradients. Bump ImGui
  to the newest upstream (v1.93.1 today) as one standalone commit in M2.
- **Library:** an adapter over `CafeTitleList`, `GameInfo2`, `ParsedMetaXml`, `iosu::pdm` and `CemuConfig`
  (favourites and custom names).
  - Artwork comes from the user's own `meta/iconTex.tga` (tiles) and `meta/bootTvTex.tga` (info panel), decoded on a
    worker thread.
  - Genre and description do not exist in Cemu's data, so they are dropped.
- **Input:** one pad hub owns the scePad handles (Crux2's pattern). The launcher and Cemu's future `PS5PadController`
  (M7) both read from it.
- **Logo:** the owner's PNG is used as supplied, drawn as an image on a rounded "logo plate" (§8.1).
- **PC preview:** the same UI code runs through a backend interface (Crux2's `preview.cpp` pattern), rasterised in
  software or on lavapipe offscreen. This is a test tool only.

---

## 1. Rendering before, between and after titles

### 1.1 What exists (VERIFIED)

**Who owns the renderer**
- `g_renderer` is a global `std::unique_ptr<Renderer>` (`Cafe/HW/Latte/Renderer/Renderer.cpp:17`, `Renderer.h:206`).
- The frontend creates it:
  - **wx:** the `VulkanCanvas` constructor runs `g_renderer = std::make_unique<VulkanRenderer>()` and then
    `InitializeSurface(size, main)` (`gui/wxgui/canvas/VulkanCanvas.cpp:31-36`).
    `MainWindow::FileLoad` → `CreateCanvas()` runs just before `CafeSystem::LaunchForegroundTitle()`
    (`gui/wxgui/MainWindow.cpp:619-620`).
  - **Cemu-nx:** the same (`nx/main:src/platform/switch/SwitchRenderer.cpp:258-259`, called from
    `WindowSystemSwitch.cpp:808`).

**Initialisation runs on the Latte thread**
- `Latte_ThreadEntry` calls `g_renderer->Initialize()` (`Cafe/HW/Latte/Core/LatteThread.cpp:122`).
- `VulkanRenderer::Initialize` (`VulkanRenderer.cpp:1908-1915`) does the following:
  - `Renderer::Initialize()`: a new `ImFontAtlas` and two ImGui contexts, TV and Pad (`Renderer.cpp:47-63`);
  - `InitFirstCommandBuffer`, which asserts `currentCommandBuffer == nullptr` (`:2185-2187`);
  - `CreatePipelineCache`, which starts the save thread (`:2444-2482`);
  - `ImguiInit` (`:1859-1903`), which needs the main swapchain (`MinImageCount`);
  - `CreateNullObjects`.
- `Latte_Start` is called during the title's start-up (`CafeSystem.cpp:412`), after `LaunchForegroundTitle`
  (`:977-985`).
- Before a title runs, Latte draws `DrawEmptyFrame` (`LatteThread.cpp:162-170`). No Latte thread exists before
  `Latte_Start`.

**Teardown deletes the renderer**
- `ShutdownTitle` → `Latte_Stop` (`CafeSystem.cpp:1129-1134`, `LatteThread.cpp:234-242`) → `LatteThread_Exit`.
- `LatteThread_Exit` calls `g_renderer->Shutdown()`, which destroys the ImGui contexts and font textures
  (`VulkanRenderer.cpp:1917-1932`, `Renderer.cpp:65-71`). It then **deletes the renderer** (`LatteThread.cpp:249-270`).
- So upstream re-creates the renderer for every title. wx destroys the canvas at stop
  (`MainWindow.cpp:1774-1777`).

**Frame recipe outside Latte's normal frames** (`LatteShaderCache.cpp:509-522`; the loading screen at `:562-662`):

```
BeginFrame(true) → ImguiBegin(true) → draw → ImguiEnd() → SwapBuffers(true, true)
```

- `VulkanRenderer::ImguiBegin` (`:2097-2115`): acquires the image, ends the render pass, creates the fonts texture,
  then runs `ImGui_ImplVulkan_NewFrame`, `ImGui_UpdateWindowInformation` and `ImGui::NewFrame`.
- `Renderer::ImguiBegin` (`Renderer.cpp:73-96`) sets `DisplaySize` from `WindowSystem::GetWindowPhysSize` and calls
  `ImGui_PrecacheFonts`.

**Fonts**
- `ImGui_PrecacheFonts` builds the sizes that `ImGui_GetFont(size)` requested, as Lato + FontAwesome
  (`imgui/imgui_extension.cpp:49-110`).
- Each new size costs `Flush(true)` + `DeleteFontTextures()` (`WaitDeviceIdle`), so it causes a hitch.

**Texture upload**
- `VulkanRenderer::GenerateTexture(rgb, size)` takes **RGB** and adds alpha 255 (`VulkanRenderer.cpp:2128-2146`).
- It records into `m_state.currentCommandBuffer`, so it must run on the renderer's thread, between `ImguiBegin` and the
  swap.
- Each texture costs a dedicated `vkAllocateMemory` for the image, plus a staging buffer kept until delete, plus a
  sampler and a descriptor set (`imgui/imgui_impl_vulkan.cpp:1317-1470`).
- `DeleteTexture` calls `WaitDeviceIdle` (`VulkanRenderer.cpp:2149-2153`).
- There is **no mip-mapping**: a sampled texture drawn much smaller than its size aliases.

**In-game overlay**
- `LatteOverlay_render` runs inside `ImguiBegin/End` on the Latte thread (`LatteRenderTarget.cpp:994-999`).
- Cemu-nx hooks its menu there (`nx/main: LatteOverlay.cpp:536` `SwitchOverlay_Render()`).

### 1.2 What the reference ports did (VERIFIED)

- **Cemu-nx:**
  - It has no launcher inside Cemu: an external launcher hands over the game through handoff files
    (`WindowSystemSwitch.cpp:826-880`).
  - It creates the renderer per boot (`:806-825`).
  - Its in-game menu is ImGui, inside `LatteOverlay`.
- **wx:**
  - The renderer and canvas are made per title.
  - `EndEmulation` is commented *"unfinished - memory leaks and crashes after repeated use (after 3x usually)"*
    (`MainWindow.cpp:1774`).

### 1.3 Why one renderer kept for the whole process is not the minimal design (VERIFIED + INFERRED)

1. **The constructor depends on the title.** It reads `CafeSystem::GetForegroundTitleId()` for the one-title RADV
   workaround (`VulkanRenderer.cpp:580-587`).
   - That block is `#if BOOST_OS_LINUX`, and PS5 builds as `BOOST_OS_BSD` (`Common/platform.h:8-12`).
   - So the RADV workaround is currently **not compiled on PS5**. That is a separate M3 risk.
2. **`Initialize()` depends on the title.** `CreatePipelineCache` opens `shaderCache/driver/vk/<titleId>.bin`
   (`:2444-2452`).
3. **`Initialize()` cannot run twice.**
   - It re-creates the ImGui contexts, and the old ones leak.
   - It re-records command buffer 0.
   - It starts a second pipeline-cache save thread.
4. **Latte's exit deletes the renderer anyway** (`LatteThread.cpp:261-266`).

Keeping one renderer would need about four guarded patches. ARCHITECTURE §4.6/§4.9 ("one swapchain owned by the
renderer the frontend creates at start") should therefore be read as "one at a time".

### 1.4 Recommended design (RECOMMENDATION)

1. **Launcher start (main thread)**
   - Run `WindowSystem::Create()`.
   - Create the renderer: `g_renderer = std::make_unique<VulkanRenderer>()`, then
     `InitializeSurface({w, h}, true)`, then `g_renderer->Initialize()`.
   - With no title, the driver pipeline cache key is 0. Add a guarded "no title → no driver-cache load/save" rule to
     the §4.11 write-policy hook.
2. **Launcher frame (60 Hz FIFO)**

   ```
   PadHub::Poll → UI update → BeginFrame(true) → ImguiBegin(true) → draw → ImguiEnd() → SwapBuffers(true, false)
   ```

   - Upload at most about 4 textures per frame, inside the ImGui pass.
   - Batch texture deletes, because each one waits for the device.
3. **Play**
   - A worker thread runs `PrepareForegroundTitle` (`CafeSystem.cpp:892-918`; it does not touch the renderer). The UI
     shows "Preparing…".
   - On success, the main thread:
     - releases the UI textures;
     - runs `g_renderer->Shutdown()` and then `g_renderer.reset()` (the `LatteThread_Exit` order);
     - creates a new `VulkanRenderer` and calls `InitializeSurface`;
     - calls `LaunchForegroundTitle()`.
   - Latte then owns the renderer and shows its shader-cache screen.
4. **In game**
   - The main thread polls the pad hub, watches the menu chord and services exit.
   - The quick menu is drawn on the Latte thread, through one guarded call in `LatteOverlay_render`.
5. **Quit to library**
   - Call `ShutdownTitle()` from the main thread; Latte destroys the renderer.
   - Repeat step 1, and restore the tab, page and selected title id from memory.
6. **Fallback (Q8):** if cycling leaks, or VideoOut cannot re-create the display, relaunch the title process through
   `sceSystemServiceLoadExec` (UNVERIFIED on the owner's stack).

Test on the console first (INFERRED): RADV + VideoOut destroy/re-create cycles, the time of each transition, and the
leak budget over 10 cycles.

---

## 2. Toolkit: ImGui vs PS5_VKHomebrewUI (hui) vs RmlUi

### 2.1 Versions (VERIFIED)

| Copy | ImGui version | Source |
|---|---|---|
| Cemu's pin | `f65bcf48` = **1.89.5 WIP** | `dependencies/imgui/imgui.h:25` |
| Upstream newest tag | **v1.93.1** (then v1.93.0, v1.92.9) | `git ls-remote`, 2026-12-21 |
| PSFlycast | 1.92.6 | `core/deps/imgui/imgui.h:32` |
| PS5_VulkanTemplate | 1.65 | `external/imgui/imgui.h:26` |

### 2.2 What the mockup needs, mapped to ImGui

| Mockup element | ImGui approach |
|---|---|
| Rounded panels, pills, tiles | `AddRectFilled(rounding)` |
| Rounded cover images | `AddImageRounded` |
| Selection outline and glow | Layered `AddRect` |
| Gradients on rounded shapes | `ShadeVertsLinearColorGradientKeepAlpha` (`imgui_internal.h`) |
| Soft shadows | A procedurally generated 9-slice texture, made at start (no asset) |
| Animation | App-side easing |
| "Translucent" panels | A white panel at about 85% alpha. There is no backdrop blur without new pipelines. |

All of this costs very little at 4K.

### 2.3 The alternatives

- **hui** (GPL-3.0, clone `2188642` at `/home/user/cemu-research/PS5_VKHomebrewUI`):
  - It takes the caller's `VkDevice`, queue and render pass (`src/gfx/vk/vk_renderer.hpp`), so it would not need a
    second device.
  - It has SDF rounded rects, shadows, glow and glass blur (`src/gfx/draw_list.hpp:82-147`).
  - But Cemu must keep ImGui for its overlay, swkbd, erreula and loading screen (`swkbd.cpp:405`,
    `erreula.cpp:372`, `LatteShaderCache.cpp:559`). Adding hui puts a second UI pipeline, font system and texture
    path into `VulkanRenderer`.
- **RmlUi**: it needs its own render interface plus a CSS runtime. Rejected.

### 2.4 Recommendation and bump scope

**Recommendation: ImGui.** This is the same as OPEN-QUESTIONS Q4, and the same as Crux2 and PSFlycast.

**Bump to v1.93.1** as one standalone M2 commit, after reading the 1.92/1.93 changelogs. Files it touches:
- `src/imgui/imgui_impl_vulkan.cpp`: Cemu's fork (`GenerateTexture` / `DeleteTexture` / `ImGuiTexture`). 1.92
  replaces `ImTextureID` with `ImTextureRef` and adds `ImGuiBackendFlags_RendererHasTextures`.
- `imgui_impl_opengl3.cpp` and `imgui_impl_metal.mm`, so the PC and macOS builds stay green.
- `imgui_extension.cpp`:
  - `io.NavInputs` (`:165-190`) becomes `AddKeyEvent(ImGuiKey_Gamepad*)`;
  - `io.ImeWindowHandle` (`:134-138`) goes;
  - the per-size font cache (`:49-110`) becomes `PushFont(font, size)`.
- `Renderer.cpp`, `VulkanRenderer.cpp:2097-2158`, `OpenGLRenderer.cpp`, `MetalRenderer.cpp`.
- The `ImGui_GetFont` callers: `LatteOverlay.cpp`, `LatteShaderCache.cpp`, `swkbd.cpp`, `erreula.cpp`.
- About 12 files in all. wx does not use ImGui.

Until the bump lands, use only `ImDrawList` calls that work in both versions.

---

## 3. Game library

### 3.1 What exists (VERIFIED)

**`CafeTitleList`** (`Cafe/TitleList/TitleList.h:18-56`)
- Calls: `Initialize(cacheXml)`, `AddScanPath`, `SetMLCPath`, `Refresh()` (async worker, `TitleList.cpp:170-180`),
  `IsScanning`, `WaitForMandatoryScan`.
- `RegisterCallback` replays the known titles, then sends `TITLE_DISCOVERED` / `TITLE_REMOVED` / `SCAN_FINISHED`
  (`TitleList.h:6-16, 34`).
  - These events arrive on the worker thread **while it holds `sTLMutex`** (`TitleList.cpp:306-313`). The UI must
    only queue them.
- Lookups: `GetGameInfo(titleId)` → `GameInfo2` (base, update, AOC; `HasUpdate` / `HasAOC`, `GameInfo.h:37-60`),
  `GetFirstByTitleId`, `FindBaseTitleId`, `AcquireInternalList` / `Release`.
- The PS5 `HeadlessInit` already runs `Initialize`, the scan paths from `GetConfig().game_paths`, the MLC, `Refresh`,
  and `CafeSaveList` (`src/platform/ps5/frontend/Init.cpp:49-62`).

**Formats and errors**
- Formats: folder, `.wud`, `.wux`, `.wua`, NUS, `.wuhb`, and `.rpx`/`.elf` (`TitleList.cpp:336-347`,
  `TitleInfo.h:136-145`).
- `InvalidReason` values: `BAD_PATH_OR_INACCESSIBLE`, `UNKNOWN_FORMAT`, `NO_DISC_KEY`, `NO_TITLE_TIK`.
  `NO_TITLE_TIK` and `MISSING_XML_FILES` share the value 4 (`TitleInfo.h:147-155`), so the UI cannot tell them apart.

**`TitleInfo`** (`TitleInfo.h:221-237`)
- From `app.xml`: `GetAppTitleId`, `GetAppTitleVersion`, `GetAppSDKVersion`, `GetAppGroup`, `GetAppType`.
- From `meta.xml`: `GetMetaTitleName`, `GetMetaRegion`, and `GetMetaInfo()` → `ParsedMetaXml`.
- Also `GetFormat`, `GetPath`, and `GetUID` (the UID does not persist across sessions).

**`ParsedMetaXml`** (`ParsedMetaXml.h:6-20, 56-115`)
- Per language: `m_long_name[12]`, `m_short_name[12]`, `m_publisher[12]` (a public member; there is no getter).
- Also `m_product_code`, `m_company_code`, `m_region`, `m_version`, `m_title_id`, `m_content_platform`.

**User data**
- Custom names and favourites: `GetConfig().Get/SetGameListCustomName` and `Is/SetGameListFavorite`
  (`CemuConfig.h:521-526`; wx uses them at `wxGameList.cpp:386, 459, 514, 710`).
- Play time and last played: `iosu::pdm::GetStatForGamelist` (`iosu_pdm.h:16-37`, `iosu_pdm.cpp:342-370`).
  - Source: `mlc/usr/save/system/pdm/80000001/PlayStats.dat`, plus the legacy minutes in `settings.xml`.
  - Loaded at `SystemLaunch` (`:432-437`), so the launcher can read it.
  - Written once a minute while a game runs (`:388-409`).
- Saves: `CafeSaveList`.

**Icons**
- wx mounts the title at a temporary FSC path, reads `meta/iconTex.tga` or `iconTex.tga.gz` (zlib), decodes with
  wxImage, then unmounts (`wxGameList.cpp:1324-1384`). This works for every format.
- No TGA decoder exists outside wx, and stb is not vendored. Either write a small TGA decoder or vendor `stb_image.h`
  (public domain / MIT; Crux2 ships `LICENSE.stb`). libpng is linked (`Renderer.cpp:9`).
- Large art for the info panel: **`meta/bootTvTex.tga`** (1280×720). This follows the standard Wii U `meta/` layout
  (INFERRED); Cemu does not read this file today.
- `iconTex` is 128×128 (INFERRED), so on 4K tiles it looks soft. Offer user covers from
  `<data>/covers/<titleId16>.png`.

### 3.2 Not available, so never shown or invented (VERIFIED)

`ParsedMetaXml` reads no genre, description, rating or player count.

- Replace the mockup's "Action-Adventure" and description line with real fields: publisher, product code, region,
  base and update versions, DLC, save, last played, play time.
- The mockup's "Wii U" badge is a trademark logotype. Use a plain text badge instead ("Wii U", or the format).

### 3.3 Duplicates

Several `TitleInfo` entries can share one title ID. Show one row per base title, as wx does, and list the alternatives
in Game Information.

### 3.4 Adapter (RECOMMENDATION)

```cpp
struct LibraryEntry { TitleId baseId; std::string name; bool customName; std::string publisher, productCode;
  CafeConsoleRegion region; uint16 baseVersion; std::optional<uint16> updateVersion; bool hasDlc, hasSave, favourite;
  TitleInfo::TitleDataFormat format; uint32 minutesPlayed; Date lastPlayed; std::vector<fs::path> sources; };
class ILibrary { // snapshot model; the UI thread only reads snapshots
  virtual uint64 Generation() = 0;   // bumped by queued DISCOVERED/REMOVED/SCAN_FINISHED
  virtual std::vector<LibraryEntry> Snapshot(SortKey, std::string_view filter) = 0;
  virtual bool Scanning() = 0; virtual void Rescan() = 0;
  virtual void SetFavourite(TitleId, bool) = 0; virtual void SetCustomName(TitleId, std::string) = 0;
  virtual ArtHandle Icon(TitleId) = 0; virtual ArtHandle BootTv(TitleId) = 0; // async, LRU, placeholder until ready
};
```

---

## 4. Launching and returning

The sequence mirrors `MainWindow::FileLoad` (`:497-622`). VERIFIED.

1. **Resolve the title**
   - Build `TitleInfo t{path}`.
   - If it is valid, call `CafeTitleList::AddTitleFromPath`, then `FindBaseTitleId`. If that fails, show "base files
     not found" (`:504-511`).
2. **Prepare it** with `PrepareForegroundTitle(base)` (`CafeSystem.cpp:892-918`).
   - This waits for the mandatory scan, mounts, loads the game profile, sets up memory and the recompiler, and loads
     the RPX.
   - Result codes: `PREPARE_STATUS_CODE {SUCCESS, INVALID_RPX, UNABLE_TO_MOUNT}` (`CafeSystem.h:33-38`).
   - Invalid titles have their own messages (`MainWindow.cpp:556-569`).
   - A bare `.rpx` or `.elf` goes through `PrepareForegroundTitleFromStandaloneRPX` (`:536-547`).
3. **Start it**
   - Create the renderer (§1.4), then call `LaunchForegroundTitle()`. That waits for `PPCTimer_waitForInit`, then
     detaches the title thread (`CafeSystem.cpp:977-985`).
   - A renderer exception shows the error screen (`VulkanCanvas.cpp:37-45`).
4. **Stop it** with `ShutdownTitle()` (`CafeSystem.cpp:1129-1160`), called from the main thread.
   - A game can also exit by itself. Detect that through `IsTitleRunning`, `CafePPCProcessExit` (`CafeSystem.h:15`)
     and `GetForegroundTitleReturnStatus` (`:63`).

**Libretro fixes (VERIFIED in the `libretro` remote, mapped to PS5 as INFERRED)**
- **`f6388d6e`:** `FreeMemory(…, true)` must discard pages, and the recompiler must release its reservation. Without
  this fix, each session leaked about 600 MB. `src/platform/ps5/memory/MemMapperPS5.cpp` must truly decommit.
- **`ee143fcc`:** `PPCTimer_init`'s 3-second thread must finish before teardown.
  - `LaunchForegroundTitle` already waits for it.
  - The launcher's "quit to home" must wait as well.
- wx's own warning (`MainWindow.cpp:1774`) means cycling between titles is unproven upstream (Q8 fallback).

---

## 5. Settings

### 5.1 Inventory by category (VERIFIED: `config/CemuConfig.h:392-556`, `wxCemuConfig.h:76-105`, `GameProfile.h:22-72`)

| Category | Show on PS5 | Applies | Hide (wx-only / PC-only) |
|---|---|---|---|
| General | `console_language`, `play_boot_sound`, account `m_persistent_id`, online (off, Q11) | next title | `language`, `msw_theme`, `use_discord_presence`, `fullscreen*`, `feral_gamemode`, `check_update`, `disable_screensaver`, `permanent_storage`, `save_screenshot` |
| Graphics | `vsync`; up/downscale filter; `fullscreen_scaling`; gamma override; `async_compile`; `gx2drawdone_sync`; `vk_accurate_barriers`; `overlay.*`, `notification.*`; graphic packs; PS5 output mode (`ps5.ini`) | vsync live (`UpdateSwapchainProperties`, `VulkanRenderer.cpp:3040-3046`); filters, scaling and overlay live (INFERRED); barriers, async and packs at title start; output mode needs an app restart | `graphic_api`, `vk_graphic_device_uuid`, Metal options |
| Audio | `audio_delay`, channels, volumes, PS5 GamePad sound (Q9) | game restart while running (`GeneralSettings2.cpp:2294-2297`) | `audio_api`, device names |
| Controls | profiles per slot, emulated type, mappings including Screen toggle (`VPADController.h:46`) | live (INFERRED) | `dsu_client` |
| Storage | `game_paths` (→ `Refresh`), `mlc_path` (app restart, `GeneralSettings2.cpp:2410, 2431`), cache location / write policy (`ps5.ini`) | as noted | — |
| Advanced | `cpu_mode`, `log_flag`, `advanced_ppc_logging`, emulated USB portals, PS5 test switches (ARCHITECTURE §4.12) | next title | `crash_dump`, `gdb_port`, `gpu_capture_dir` |

Defaults stay upstream-accurate. Each row is marked Live, Next title or App restart.

### 5.2 Game Settings = `GameProfile`

- Fields shown: `loadSharedLibraries`, `startWithPadView`, `accurateShaderMul`, `shaderFastMath`,
  `positionInvariance`, `precompiledShaders`, `threadQuantum`, `cpuMode`, `disableAudio`, `controllerProfile[8]`.
- Hidden: `graphics_api` and the Metal options.
- All of them apply at the next title start.

### 5.3 Manage Updates

What Cemu really supports:
- Detecting installed updates and DLC, with versions (`GameInfo2`).
- Installing an extracted update or DLC folder into the MLC. wx's `GameUpdateWindow` copies with a backup and
  rollback (`GameUpdateWindow.cpp:33-110, 200-300`).
- Converting to WUA (`wxTitleManagerList.cpp:247-560`).
- Deleting a title.

Limits for the PS5 frontend:
- The copy and conversion code is tied to wx. It must be factored into non-wx jobs.
- Both are **large NVMe writes** (ARCHITECTURE §4.11).
- There is no online update download.

### 5.4 Game Information

Fields to show:
- Title ID and names.
- Publisher, product code and company code.
- Region.
- Base, update and DLC versions, and the SDK version.
- Format and source paths.
- Whether a save exists.
- Play time and last played.

---

## 6. Input

### 6.1 How Crux2 reads the pad (VERIFIED, `Crux2/ps5/frontend/ps5_input_source.cpp`)

- Calls (`:67-77`):
  - `sceUserServiceInitialize`, `GetInitialUser`, `GetLoginUserIdList`;
  - `scePadInit`, `scePadOpen(user, 0, 0, nullptr)`, `scePadGetHandle`, `scePadRead(h, s, 16)`, `scePadClose`;
  - `scePadSetVibrationMode(2)`, `scePadSetVibration`, `scePadSetLightBar`.
- Motion sensing and trigger effects are found through `FindFunction` NIDs (`:384, :401`).
- Samples are 120 bytes, with `connected` at 0x4c (`:89-117`).
- While the shell owns the pad, samples carry `PAD_INTERCEPTED = 0x80000000`; Crux2 zeroes them (`:137`, `:1150-1160`).
- **A second `scePadOpen` for the same user fails** (`:568-569`).
- When `scePadRead` returns an error, Crux2 closes and reopens the pad (`:1139-1147`).

### 6.2 Pad hub (RECOMMENDATION)

- `ps5/input/PadHub` is the only code that calls `scePad*`. It polls once per frame on the main thread.
- It feeds edge and repeat events to the launcher, and raw state to `PS5PadController` (M7).
- While a game runs, launcher navigation is off, but the hub still watches the menu chord.
- Navigation keeps its own focus state (Crux2's `bp_draw.cpp:1405-1425` `readInput`), not ImGui navigation.
- Button map:

| Input | Action |
|---|---|
| D-pad, left stick (with repeat) | Navigate |
| Cross | Confirm |
| Circle | Back |
| Square | Context menu |
| Triangle | Info |
| L1 / R1 | Page or tab |
| L2 / R2 | Scroll |
| Options | Main menu |

### 6.3 Conflicts to resolve

- **Options is the Wii U + button in game.** The in-game menu chord must not take a plain Options press. Candidates:
  holding Options, or the right half of the touchpad.
  - Crux2 opens its menu with Options (`README.md:159,170`).
  - ARCHITECTURE §4.8 has the PS button opening the menu. No source shows a PS-button event reaching a title
    (UNVERIFIED).
- **The mockup's "GamePad: press (+) to toggle" is wrong for this port.**
  - The toggle is the VPAD `kButtonId_Screen` mapping (`VPADController.h:46`, read at
    `LatteRenderTarget.cpp:1011-1024`).
  - The planned default is a touchpad click on the left half (§4.8).
  - The hint must show the profile's real binding, and only where a GamePad view exists (in game or in the quick
    menu).
- **Touchpad:** in the launcher it is unused or scrolls. In game it belongs to `VPADController`.
- **Connect and disconnect:** detect through the hub's `connected` flag, `scePadRead < 0`, and a rescan of users
  (Crux2 `:595-640`).

---

## 7. System time and controller indicator (VERIFIED)

- **Clock:** `time()` + `localtime_r` + `strftime("%H:%M")`. This is what Crux2 (`bigpicture/bp_draw.cpp:1689-1694`)
  and PSFlycast (`shell/ps5/bigpicture.cpp:1411`) do.
  - On PS5, `localtime_r` is `ps5_localtime_r` (`ps5platform/libc.h:11, 95`): the system `localtime`, under a lock
    (`platform/src/libc.c:60-69`).
  - That it applies the console's time zone is INFERRED: the owner's titles ship this clock.
  - Use a 24-hour clock, or make it a setting.
- **Controller indicator:** count the connected pads from the hub. This follows Crux2's `s_padsConnected`
  (`bp_draw.cpp:1413-1419`).
  - None of the owner's titles reads a battery level, so do not show battery.

---

## 8. Fonts and assets (VERIFIED from the font name tables)

### Fonts already bundled with Cemu

| Font | File | Licence |
|---|---|---|
| **Lato Medium** (embedded, zlib) | `src/resource/CafeDefaultFont.cpp` | SIL OFL 1.1 (© tyPoland, RFN "Lato") |
| **Noto Sans JP / SC Medium** (+ Kr, Tw) | `bin/resources/sharedFonts/CafeStd.ttf`, `CafeCn.ttf`, `CafeKr`, `CafeTw` | SIL OFL 1.1 (© Adobe) |
| Font Awesome 5 (embedded, `resource/CMakeLists.txt:18`) | `src/resource/fontawesome-webfont.ttf` | Font: OFL 1.1; icons: CC BY 4.0 |

- Cemu ships no licence texts for these fonts. Add the OFL texts to `ps5/notices`.
- Crux2, for comparison, uses Roboto (Apache-2.0), a Noto CJK subset and Twemoji (`ps5_host.cpp:593-617`,
  `ps5/ASSETS.md`).

### Recommendations

- **UI font:** Nunito (SIL OFL 1.1; rounded; about 300 KB per weight). Use Lato instead if no new asset is wanted.
- **Fallbacks and icons:** merge the Cafe* Noto fonts for non-Latin titles, plus Font Awesome for icons.
- **Missing cover:** a placeholder drawn at run time, with a light-blue gradient, the short name and a format badge.
- **No Nintendo art** (from the mockup) in the repo, the package or the test fixtures. The PC preview uses invented
  titles and generated covers (Crux2 `ps5/tests/bigpicture/preview.cpp:25`).

### 8.1 Owner's logo: `cemu-ps5-logo.png` (VERIFIED by decoding the file)

**The file**
- 2172×724, 8-bit RGB, **no alpha**.
- The lettering ("Cemu" dark grey, "-PS5" in a blue→cyan gradient, "by Press5elect" in grey) covers the pixel box
  **x 264–1912, y 228–542**. That is about 76% of the width and 43% of the height, centred.
- The rest is an opaque light background with soft curves. Corner and edge samples: `#E5F5FD`, `#DBF3FD`,
  `#E0EFFC`, `#DCF1FB`, `#F1F8FD`, `#EEF7FE`; top centre `#F8FBFE`.
- That background is close to the header colours (#EAF0F5 / #F5F7FA) but slightly more blue.

**How to use it as supplied (RECOMMENDATION)**

1. **Package** the file unchanged at `resources/ui/cemu-ps5-logo.png` in the title folder.
   - Decode it with libpng (already linked).
   - Upload it with `VulkanRenderer::GenerateTexture`, which takes RGB, so the format already fits.
2. **Make size variants once at start-up.** The textures have no mips, and drawing 2172 px wide at about 660 px would
   alias.
   - On the CPU, area-average or Lanczos the image down to each displayed size (header, splash, About) at the output
     resolution.
   - This is resizing only, which the owner's rule allows.
3. **Header: show the whole image as a "logo plate".** Draw it with `AddImageRounded` (radius about 18 logical px), a
   soft shadow, and a 1 px white hairline, in the header's left slot.
   - Size: about 300×100 logical px at 1080p logical (600×200 at 4K). The lettering is then about 45 px tall, close
     to the mockup's logo.
   - The plate reads as one more floating white panel, which fits the mockup's style, so its background never has to
     blend into #EAF0F5.
   - The header height and the tab row must fit a 3:1 plate.
4. **Do not alpha-key, recolour, mask out the background or retrace the lettering.** Each of these changes the art.
   - ImGui blending is alpha-over only, so a multiply blend would need a new pipeline. Reject it.
   - If the owner wants the lettering alone in the header, cropping to the lettering box (x 264–1912,
     y 228–542, plus a margin) is the only acceptable change, and only with the owner's approval. Even cropped, the
     background stays opaque, so the plate is still needed.
5. **Splash and loading:** the full image, centred, about 50% of the screen width, on the plain #F5F7FA background,
   with a fade-in.
6. **About:** the full image at the top, then the licence and attribution text ("Cemu-PS5 by Press5elect",
   GPL-3.0-or-later + the §7(b) term, Cemu's MPL-2.0, the font licences).
7. **Fallback** if the file is missing: a text wordmark in the UI font. Never a redrawn logo.

---

## 9. Storage and NVMe writes

| Data | Where | Policy |
|---|---|---|
| Library cache | `title_list_cache.xml` (`Init.cpp:49`) | Already written only when dirty (`TitleList.cpp:17, 299, 320-323, 504`) |
| `settings.xml` | user data | `Save()` rewrites the whole file (`CemuConfig.cpp:10`). The UI saves once when leaving Settings / Favourites / Rename. |
| Icons | RAM only by default | 64 KiB each, about 19 MiB for 300 titles |
| `bootTvTex` | RAM only | Focused title only (3.6 MiB) |
| Logo variants | RAM only | Generated at start, never written |
| Optional icon cache (only if console scans of WUD/WUX prove slow) | `<cache>/ui/icons/<id>_<ver>.rgba` | Written once if absent; about 64 KiB each; on the selected cache drive |
| UI state | `ps5.ini` | Written at quit or launch, only if it changed |
| Launcher pipeline cache | `cache/shaderCache/driver/vk/0000000000000000.bin` (`VulkanRenderer.cpp:2367-2415`) | Turn off when there is no title |
| PDM `PlayStats.dat` | MLC | One small write a minute during play (upstream, accurate) |

---

## 10. Module structure and plan (RECOMMENDATION)

### 10.1 Files under `src/platform/ps5/ui/`

| Path | Responsibility |
|---|---|
| `Theme.{h,cpp}` | Every colour (#EAF0F5, #F5F7FA, #00A7D1, #00C8F0, #343A40, #687586, #FFFFFF), radius, spacing, type size and timing. Layout is designed for 1920×1080 and scaled to the output. |
| `DrawKit.{h,cpp}` | Panel, pill, 9-slice shadow, glow ring, gradient, rounded image, logo plate, easing |
| `TextureHost.{h,cpp}` | `Upload` / `Release`, a per-frame budget, batched deletes, CPU downscale helper. Console implementation over `GenerateTexture` / `DeleteTexture`. |
| `LauncherLoop.{h,cpp}` | Main-thread loop; renderer create/destroy (§1.4); states Library ↔ Preparing ↔ InGame ↔ Stopping ↔ Error |
| `backend/ILauncherBackend.h` | The UI's single interface to the core (Crux2 `bp.h:266-321` pattern) |
| `backend/CemuBackend.{h,cpp}` | The only file that includes Cemu core headers |
| `backend/ArtworkLoader.{h,cpp}` | Worker thread: FSC temp mount, iconTex / bootTvTex (.gz), TGA and PNG decode, LRU, hand-off to the UI |
| `backend/LaunchController.{h,cpp}` | Prepare on a worker; error mapping; `ShutdownTitle` + watchdog |
| `backend/SettingsModel.{h,cpp}` + `settings/inventory.json` | One row per setting: store, category, when it applies, visibility, accuracy note |
| `input/PadHub`, `input/NavInput` | scePad ownership; edge and repeat; action map |
| `screens/` | Header, GameGrid (6×2, pages, arrows), InfoPanel, HintBar, ContextMenu, Settings, GameSettings, ManageUpdates, GameInfo, About, Splash, Dialogs / Toasts, QuickMenu (in game, Latte thread) |

**Upstream touch points**
- One guarded call in `LatteOverlay.cpp`.
- The "no title" guard for the driver cache in `VulkanRenderer.cpp`.
- The ImGui bump.
- Optionally, an RGBA `GenerateTexture`.

### 10.2 Milestones

| Frontend milestone | Needs | Content | Testable on PC |
|---|---|---|---|
| F-M1 | M1 | Theme, DrawKit, every main-screen widget, focus model, logo plate, fake backend, preview harness | yes |
| F-M2 | M2 (ImGui bump) | `CemuBackend`, `ArtworkLoader`, sort / search / favourites | partly, with the owner's dumps or homebrew `.wuhb` |
| F-M3 | M3 | `LauncherLoop` on Cemu's renderer at 60 fps, `TextureHost` on Vulkan | console only |
| F-M4 | M6 | `LaunchController`, handover, error screens, quick menu | console only |
| F-M5 | M7 | Settings, `GameProfile` editor, Manage Updates jobs, polish, profiling | partly |

### 10.3 PC preview

Constraints (VERIFIED):
- Cemu's PC build still requires wx (`CMakeLists.txt:166`).
- A `VulkanRenderer` needs a real surface.
- Lavapipe (`/opt/lavapipe`) has no `VK_KHR_display`, and Cemu has no headless surface.

So the preview is a separate test program, `ps5/tests/frontend-preview` (ARCHITECTURE:139-141).
- It builds `ui/` with a fake backend on stock ImGui.
- It renders either in software (Crux2 `preview.cpp:1-25`, PPM → PNG) or through ImGui's Vulkan backend on lavapipe,
  offscreen.
- It produces screenshots to compare with the mockup, plus crawl and bench modes.
- It is a test tool only, so the title's one-device rule is untouched.

---

## 11. Top risks

1. RADV + VideoOut renderer destroy/re-create cycles: stability and transition time. Fallback: relaunch the process
   per game (Q8).
2. Leaks when cycling titles in one process (wx's own warning; libretro `f6388d6e`). `MemMapperPS5` must truly
   decommit.
3. The ImGui 1.93 bump rewrites Cemu's custom Vulkan backend and font cache, and the PC builds must stay green.
4. Input: Options/+ conflicts with the menu chord, and PS-button access is unverified.
5. 128 px icons look soft on 4K tiles. The mockup's look depends on art users may not have, so plan user covers and a
   good placeholder.
6. The logo has an opaque background, so the header needs the plate design. A lettering-only header needs the owner to
   approve a crop.
7. The one-title RADV workaround is compiled out on PS5 (`#if BOOST_OS_LINUX`). This belongs to M3.
8. Manage Updates copy and convert are large NVMe writes. They need the large-write path and must be factored out of
   wx.
