# Cemu-PS5: the launcher (frontend)

The title's own interface: a controller-driven launcher in the place of Cemu's wxWidgets windows. The
design comes from the frontend audit (`research/07-frontend-audit.md`). This file covers milestone F-M1,
the main interface.

## Architecture

- **Dear ImGui as a drawing layer only.** The launcher adds shapes, text and images to one `ImDrawList`
  per frame (`ImGui::GetBackgroundDrawList()`). It uses no ImGui windows or widgets, so ImGui's own layout
  and its `.ini` play no part. Cemu's ImGui is bumped to v1.93.1 (`dependencies/imgui`, for every target,
  with M3); the launcher needs nothing newer.
- **Renderer-agnostic.** The launcher asks an `ITextureHost` for textures and draws into whatever draw list
  it is given. On the console it is Cemu's `VulkanRenderer` (F-M3, M3:
  `vulkan/RendererAccess` with `LauncherTextures`, driven by `frontend/LauncherDisplay`). In the PC preview it is a software rasteriser.
- **The library is an interface.** `ILibrary` hands over rows (`LibraryEntry`) and artwork. The console's
  implementation is `frontend/CemuLibrary` (CafeTitleList, GameInfo2, meta.xml, iosu::pdm, CemuConfig).
  The preview's is a folder of made-up test titles.
- **Nothing blocks the frame.** The library is built on a thread of the library. Icons and boot pictures
  are read and decoded on the artwork thread, at most 4 textures are uploaded a frame, deletes are
  batched, and a steady frame allocates nothing (measured: see below).
- **No storage writes from browsing.** The settings file is written only when you leave a category of
  Settings (or Settings itself), and only if something changed: one write a visit with changes, none
  otherwise. A title closed from the PS button keeps what was changed in the categories already left.

## Files

| File | What it is |
|---|---|
| `src/platform/ps5/ui/Theme.*` | palette, every size and timing at 1920x1080 logical, output scaling, easing |
| `ui/DrawKit.*` | rounded rects, gradients, mesh shadows and glow, images (cover/contain), text with ellipsis and wrapping |
| `ui/Icons.*` | vector icons and DualSense glyphs (Cross, Circle, Square, Triangle, D-pad, Options, touch pad, L1/R1/L2/R2) |
| `ui/WiiUInGame.*` | The In-Game Menu, its messages and the software keyboard |
| `ui/WiiUIcons.cpp` | The coloured buttons (dock, page titles, the In-Game Menu's tiles) |
| `ui/Fonts.*` | M PLUS 1 Regular/Medium/Bold at the sizes used, falling back to Cemu's embedded Lato |
| `ui/Image.*` | PNG (libpng) and TGA decoding, resizing, the texture host interface and upload queue |
| `ui/ArtworkLoader.*` | the artwork thread, the upload budget, an LRU of 120 textures |
| `ui/Library.*` | `LibraryEntry`, `ILibrary`, sorting and display helpers |
| `ui/Input.*`, `ui/PadHubPS5.*` | buttons, stick-to-D-pad, key repeat; the console's pad hub (scePad, Crux2's pattern) |
| `ui/Settings.*` | the launcher's settings: the inventory table (section, key, label, description, choices, default, where the words come from) and the store interface |
| `ui/Launcher.*`, `ui/LauncherImpl.h`, `ui/Screens.cpp`, `ui/Widgets.*` | header, tabs, Home, Library, Settings, About, overlays, hint bar |
| `ui/Controllers.*` | Cemu's Input settings (M7): the players, a player's page, the capture, through `IControllerSettings` (`frontend/InputSetup.*` on the console, `FakeControllerSettings.h` in the preview) |
| `ui/StatesPage.*`, `frontend/StateSlots.*` | a game's Save States page (`IStates`), the In-Game Menu's slots, and the start from a state |
| `ui/Pointer.*`, `input/RemotePointer.h`, `frontend/RemotePads.*` | a real Wii Remote's cursor and buttons, and a finger, on every page |
| `ui/InGameMenu.*`, `ui/OnScreenKeyboard.*` | the In-Game Menu (pausing from M7); the on-screen keyboard of Settings › Folders and of the Wii U software keyboard |
| `ui/QuickLayout.h` | which entries the In-Game Menu's More shows and in which order (Crux2's `bp_quick_layout.h`) |
| `ui/SystemUpdates.*` | System Updates: the title's own updater, the community patches' download, What's New (`ISystemUpdates`) |
| `ui/GraphicPacks.*` | a game's Community Patches page and the community packs' download window (`IGraphicPacks`) |
| `frontend/GraphicPackServices.*` | `IGraphicPacks` with Cemu's `GraphicPack2`; the download's thread (libcurl) |
| `ui/ShaderCaches.*`, `frontend/ShaderCacheServices.*`, `shadercache/CacheInstall.*` | a game's Shader Caches page (`IShaderCaches`), its download, and the merge into Cemu's cache files |
| `ui/UpdatePage.*`, `frontend/UpdateServices.*`, `updates/*` | a game's update (`IGameUpdates`), its download and what it is checked against |
| `ui/ModsPage.*`, `frontend/ModServices.*`, `mods/*` | a game's Mods page (`IMods`), its work and the files given to Cemu, and the mods' folder: the list, the order, folders and ZIP files copied in |
| `frontend/HttpFetch.*` | a file over HTTPS into memory (libcurl), for both downloads |
| `frontend/InGameServices.*` | the In-Game Menu's facts and pages with Cemu's state (packs, the game's own settings, overlay, volume, controllers) |
| `ui/GameSettings.*`, `ui/GameSettingsPage.cpp`, `frontend/GameSettingsServices.*` | a game's own settings: the values, the page, and Cemu's profile and config behind them |
| `gfxpack/MiniJson.*`, `gfxpack/MiniZip.*`, `gfxpack/PackInstall.*` | the download's JSON answer, the release's ZIP, and its extraction into `graphicPacks/downloadedGraphicPacks` |
| `src/platform/ps5/frontend/InputSetup.*` | the default controllers at the launcher and at a game's start, and Cemu's InputManager behind Input settings (M7) |
| `src/platform/ps5/frontend/CemuLibrary.*` | the console's `ILibrary` over Cemu's title list (MPL-2.0, derived from Cemu's game list) |
| `src/platform/ps5/frontend/App.cpp` | the boot's headless check of the launcher (below) |
| `ps5/resources/fonts/`, `ps5/tools/make-fonts.sh` | M PLUS 1's static files, cut reproducibly to the interface's characters from the pinned upstream |
| `ps5/tests/ui-preview/` | the PC preview: `run-preview.sh`, `preview.cpp`, `DirectoryLibrary.*`, `XmlSettingsStore.h`, `make-test-titles.py` |
| `ps5/tests/settings/` | the settings' inventory test: `run-settings-test.sh`, `settings_dump.cpp`, `check-settings.py`, the baseline `inventory.json` |
| `ps5/docs/frontend/*.png` | the preview's pictures (made-up titles only) |

The title folder holds `resources/fonts/MPLUS1-*.ttf` and `resources/ui/cemu-banner.png` and `cemu-button.png` (`package.sh`).

## How to run the preview

```
ps5/tests/ui-preview/run-preview.sh /some/work/folder all        # every theme and bench, 1920x1080
ps5/tests/ui-preview/run-preview.sh /some/work/folder shots 3840x2160
```

The host needs clang++ (or `CXX`), libpng, zlib, pugixml and Python 3 with Pillow. The script makes 30
made-up titles ("Test Title 01".."30", generated pictures, some without an icon or a boot picture). It
builds the same `ui/*.cpp` the console builds, plus ImGui, and writes one PNG a screen into `shots/`. It
also checks that settings are written 0 times while on the screen and once after leaving it, and that no
texture is used after being released. `bench` measures a frame's CPU cost and counts heap allocations in
600 idle and 1400 navigating frames. It fails if there are any. Last run: 0.05 ms a frame, 0
allocations.

## What is real and what is a placeholder

| Real (F-M1) | Placeholder or not there yet |
|---|---|
| Home's top: the square logo with a soft glow (General › Animated Logo) and "by Press5elect" under it, the marks of the pages | the pad hub is opened on the console from M3 (built only) |
| Home grid 5x3, pages, focus animation, the chosen game's name, placeholders for missing or loading art | — |
| Dock: Library, Account settings, System Updates, Controllers, Folders, Settings, About | — |
| Library list with every row of the same fields | no sort or search controls yet (F-M2) |
| Settings > General (Theme, Animated Logo, Clock, Motion, Automatically check for updates, the CPU mode, Active account, System Updates), Graphics (Display Resolution, Refresh Rate, Variable Refresh Rate (VRR), Screen Layout, Second Screen Position, Second Screen Size, Cemu's Upscale filter with FSR1, Async shader compile and Full sync at GX2DrawDone()), Audio (M7: Cemu's Latency, and Device, Channels and Volume for the TV and the Gamepad), Controls (M7: Input settings, Phone GamePad, In-Game Menu Button), Folders and Debug (Boot Log, Platform Self-Test, Denormals Are Zero, Capability Dump, Graphics Driver Test, Shader Multiplication, Shader Dump, CPU Profiler, CPU Test Program, Title Mount Test, Graphics Test Program, Guest Crash Test): saved on leaving the category | — |
| About: logo, version, build, licences, trademark note | — |
| Home arranged by the player (`ui/HomeOrder.h`): Cross held for half a second picks a game up, the directions and L2/R2 move it, Cross puts it down, Circle puts it back; the game's menu then has Sort by Name. The order is written once, when a game is put down; a game that is away keeps its place, a new one comes last | PC preview; not run on the console |
| Game Information overlay, the game's menu (Square) and the menu (Options), both as tiles that say what each is for | Game Settings and Manage Updates are hidden until they work |
| Library › Saves, Settings › General › Active account, Game Information › Contents (M5) | — |
| Play (M6, built only): Starting (with the download of the game's shader caches when there are new ones), the game on Cemu's renderer, the In-Game Menu (Resume, Return to Library), back to the library on the same tab and game, a message when the game stopped on an error | M7: the game gets the DualSense as Cemu's controllers, the menu pauses it, the PS button's menu opens it, and its second entry shows the GamePad's screen on the TV; no quick save yet |
| `CemuLibrary` (rows, artwork from the game's `meta/`) | compiled and linked; it needs the core started (M2), so it is not run yet |

On the console in this build (M3, built only), `App.cpp` hands the started core's library to
`frontend/LauncherDisplay`. It makes the `VK_KHR_display` surface at the chosen resolution, constructs
Cemu's `VulkanRenderer` on it, opens the pad hub and runs the launcher at the display's rate (FIFO, 59.94 Hz, or 119.88 Hz with Refresh
Rate at 120 Hz)
until Quit. Textures are uploaded through Cemu's ImGui Vulkan backend and freed once the frame that last
used them is done. The boot log gets the mode, the frame-interval spread every 600 frames and direct memory
every 60 seconds.

## Settings and their names

The owner's rule, for every setting the launcher has or gets:

1. **A setting Cemu has keeps Cemu's words.** Its label, description (Cemu's tooltip) and choice names are
   copied word for word from Cemu's wx GUI at the pin (`src/gui/wxgui/GeneralSettings2.cpp`,
   `GameProfileWindow.cpp`, the input settings). The setting is matched by its `CemuConfig` key, never by
   its label. It is stored under Cemu's own key in `settings.xml`, so a configuration carries over to and
   from PC Cemu. There is no second copy of it.
2. **A setting Cemu does not have is written to look like Cemu's** (the same rules as Crux2's
   `docs/dev/settings-inventory.md` and OGBox's, with Cemu as the upstream):
   - the label in Title Case: a noun phrase, or Enable/Show/Use + noun;
   - a description of one or two sentences (three at most), in the present tense, starting with what the
     option does (Determines, Sets, Shows, Enables...), "When enabled, ..." for a switch, the cost or risk
     stated as Cemu states it ("Only enable when requested by a developer!");
   - Cemu's terms and American spelling;
   - choice names in Title Case, the default marked as Cemu marks one: "(recommended)" (Cemu's CPU mode,
     `GameProfileWindow.cpp:60`). An on/off pair uses Cemu's own "Disabled" / "Enabled" (Crash dump);
   - never "PS5-only", "Cemu-PS5's own", "our", "new", "now", "Experimental", version numbers, history or
     implementation details. "Takes effect at the next start" is the row's flag (`nextStart`), not words.
     The Settings screen shows the flag as Cemu does, in Cemu's words (`GeneralSettings2.cpp`): the focused
     row's description box ends with "A restart will be required for any changes to take effect" (the last
     line of Cemu's tooltips for such options, line 170), and once such a setting is changed from the value
     this start runs with, the row carries a restart mark and the status line reads "Cemu needs to be
     restarted for the changes to take effect." (line 2410).
3. **Keys of the launcher's own** follow `settings.xml`'s style: an element under a section named as Cemu
   names its sections. The launcher's are in `<Launcher>`, with lower_case keys as the wx GUI's
   `<GameList>` has them; the Debug switches are in `<Diagnostics>`, with CamelCase keys as Cemu's own
   `<Debug>` section has them (`CrashDumpUnix`, `GDBPort`). Cemu's `<Debug>` element itself is not reused:
   Cemu's config writer makes each section afresh, so a second `<Debug>` would be an element nobody reads.
   No dotted keys are saved. On the console they are a child of Cemu's own config, saved in `settings.xml`
   the way the wx GUI saves its own (`frontend/LauncherConfig.cpp`, `XMLChildConfig`); the PC preview
   writes the same shape to its own `settings.xml`.

The categories are General, Graphics, Audio, Controls, Folders and Debug, named as Cemu's tabs where it has one. The rules:

- a category holds several things to change; a setting that would be alone in one goes to General (the CPU
  mode, the account, the community patches);
- every row can be changed or opened. What is only information is in About, the boot log or Library;
- a row is there only while it does something (`SettingApplies` in `ui/Settings.cpp`, used by Settings, Game
  Settings and the In-Game Menu): VRR at 120 Hz, the second screen's rows with a layout that shows it, a
  device's Channels and Volume while the device is on. A game's own value stays shown, so that it can be put back.

**Graphics** (Cemu's General Settings tab of that name; M3):

| Label | Key in settings.xml | Choices (default first) | Description |
|---|---|---|---|
| Display Resolution | `Display/Resolution` | 2160p (recommended), 1440p, 1080p | Sets the resolution of the picture sent to the TV. The interface and the game image are scaled to fill it; a lower resolution uses less memory. |
| Refresh Rate | `Display/RefreshRate` | 60 Hz (recommended), 120 Hz | Sets the refresh rate of the picture sent to the TV. 120 Hz requires a TV that supports it; holding L1 and R1 while Cemu starts switches back to 60 Hz. |
| Variable Refresh Rate (VRR) | `Display/VariableRefreshRate` | Disabled, Enabled | When enabled, the TV shows each frame as soon as it is ready instead of at the next fixed refresh. Only applies at 120 Hz on a TV that supports VRR. |
| Screen Layout | `Display/ScreenLayout` | One Screen, Side by Side, Top and Bottom, Picture in Picture | Determines how the TV shows the Wii U's two screens. One Screen shows the TV's screen, or the GamePad's after switching to it; the other layouts show both at the same time. |
| Second Screen Position | `Display/SecondScreenPosition` | Top Left, Top Right, Bottom Left, Bottom Right (default) | Determines where the second screen is when both are shown. Side by Side uses its left or right, Top and Bottom its top or bottom. |
| Second Screen Size | `Display/SecondScreenSize` | 20%, 25%, 33% (default), 40%, 50% | Sets how much of the picture the second screen takes when both are shown. 50% makes both the same size in Side by Side and in Top and Bottom. |

All three take effect at the next start (the row's restart mark and Cemu's restart wording). Refresh Rate
and VRR are Crux2's and OGBox's switches (Crux2's Settings › Motion › Refresh rate, OGBox's Settings ›
Graphics › Display refresh rate), written here in Cemu's style. 60 Hz is the default because it is the Wii
U's own TV rate. At 120 Hz each of a game's pictures is held for two refreshes from its first picture
(`SetGuestPacing(59.94)`, M6), and the launcher gets a new frame at each refresh again after the game; at
60 Hz nothing changes. In `settings.xml` they sit with Display Resolution:
`<Display><Resolution>0</Resolution><RefreshRate>0</RefreshRate><VariableRefreshRate>0</VariableRefreshRate></Display>`.

**CPU** (M4). A setting Cemu has, in Cemu's words: the "CPU" box of the game profile window
(`GameProfileWindow.cpp:51`), its "Mode" choice (line 58, choices line 60) and its tooltip (line 63).

| Label | Key in settings.xml | Choices (default first) | Description |
|---|---|---|---|
| Mode | `cpu_mode` (Cemu's `CemuConfig::cpu_mode`) | Auto (recommended), Single-core interpreter, Single-core recompiler, Multi-core recompiler | Set the CPU emulation mode |

It is stored under Cemu's own key, with Cemu's own numbers (`CPUMode`: 0 Single-core interpreter, 1
Single-core recompiler, 3 Multi-core recompiler, 4 Auto), and the default is Cemu's (`cpu_mode{CPUMode::Auto}`;
Auto runs the multi-core recompiler). As on the PC, a game profile's own mode wins for that game. It takes
effect when the next game starts (no restart mark). The settings test fails if the numbers change.
PC Cemu has the member but neither saves nor loads it (its mode is set per game in the profile), so the
key is the member's name, at the top level of `settings.xml` where Cemu keeps its other loose keys; a PC
Cemu given this file ignores it.

![Settings, General: the CPU mode, the account and the community patches](frontend/settings-general-end.png)

Holding L1 and R1 while the title starts sets Refresh Rate to 60 Hz for that start and the following ones
(Crux2's safety net for a TV that shows nothing at 120 Hz), and skips Debug › CPU Test Program for that
start. The console reads the controllers once, before the self-test, the CPU test and the display, so the
start that sees L1 and R1 already runs at 60 Hz; once the splash is gone the launcher says so:

![Home, the start's message after L1 and R1](frontend/home-start-notice.png)

![Settings, Graphics](frontend/settings-graphics.png)

![Settings, Graphics, Refresh Rate changed to 120 Hz](frontend/settings-graphics-refresh.png)

![Settings, Graphics, Variable Refresh Rate (VRR)](frontend/settings-graphics-vrr.png)

**Debug** (Cemu's General Settings tab of that name; M2). The test switches are settings (ARCHITECTURE.md
4.12): nobody edits a file on the console. Until the display exists (M3) the console harness asks for the
same switch for one run (`ps5/tools/run.sh --setting testing.selftest=platform`, through a `test-run.txt`
the title deletes as it reads it).

| Label | Key in settings.xml | Choices (default first) | Description |
|---|---|---|---|
| Boot Log | `Diagnostics/BootLog` | When Needed (recommended), Always | Determines when the boot log is written to the title folder. When Needed writes it only after a crash or an error; Always writes it every time Cemu closes, which adds writes to the system storage. |
| Platform Self-Test | `Diagnostics/PlatformSelfTest` | Disabled, Enabled | Runs the memory, fiber, clock and storage checks at startup and writes their results to the boot log. Only enable when requested by a developer! |
| Denormals Are Zero | `Diagnostics/DenormalsAreZero` | Disabled, Enabled | When enabled, the emulated CPU threads treat denormal floating-point inputs as zero. Reduces accuracy. Only enable when requested by a developer! |
| Capability Dump | `Diagnostics/CapabilityDump` | Disabled, Enabled | When enabled, Cemu writes what the graphics driver supports to capabilities.txt in the title folder at startup. Only enable when requested by a developer! |
| Graphics Driver Test | `Diagnostics/GraphicsDriverTest` | None (recommended), No NGG Culling, No Image Compression, No Fast Clears, Full Synchronization, No Shader Optimizations, No Threaded Recording, Wait Between Render Passes | Determines which optimization of the graphics driver is turned off, to find the cause of a graphics problem. Full Synchronization makes the GPU finish each draw before the next one starts, and No Shader Optimizations compiles shaders without the driver's shader cache, so both are slow. Only change when requested by a developer! |
| Shader Multiplication | `Diagnostics/ShaderMultiplication` | Game Profile (recommended), Accurate, IEEE | Determines how shaders multiply floating-point numbers, for every game. Game Profile uses the setting of the game's profile, Accurate gives zero when either number is zero as the Wii U does, and IEEE uses the GPU's own multiplication. Only change when requested by a developer! |
| Shader Dump | `Diagnostics/ShaderDump` | Disabled, Enabled | When enabled, Cemu writes every shader it translates to dump/shaders in the data folder, as Cemu's Debug > Dump > Shaders does, which adds writes to the system storage. Only enable when requested by a developer! |
| CPU Profiler | `Diagnostics/CpuProfiler` | Disabled, Enabled | When enabled, Cemu measures what the emulated CPU, the GPU thread and the shader compile threads spend their time on in each game, and writes it to the boot log every 30 seconds. Slightly reduces performance. Only enable when requested by a developer! |
| CPU Test Program | `Diagnostics/CpuTestProgram` | Disabled, Enabled | Runs the CPU test program (tests/cemu-guest-test.rpx in the data folder) once at the next startup, before the game list, and writes its results to the boot log; holding L1 and R1 at startup skips it. Only enable when requested by a developer! |
| Title Mount Test | `Diagnostics/TitleMountTest` | Disabled, Enabled | Runs a mount test of every game in the game list once at the next startup, mounting each one as starting it would, and writes each mount to the boot log; holding L1 and R1 at startup skips it. Only enable when requested by a developer! |

CPU Test Program runs once. At the start that runs it, the title turns it off and saves that (one write to
`settings.xml`) before the program starts, so a crash or a hang in the program (it has a time limit of its
clock seconds plus 300 s) cannot keep the launcher from the next start; if that save fails, the program does
not run. Holding L1 and R1 at start skips it (it is off already). The harness's `testing.cpu_test=1` runs it
whatever the setting and the pads, for that run only. The run writes nothing to storage but the boot log:
the program's placeholder title records no play time and opens no shader cache.

The harness asks for the M3 switches for one run as `testing.capability_dump=1`, `testing.display=2160p|1440p|1080p`,
`testing.refresh=60|120`, `testing.vrr=0|1`, the M4 switches as `testing.cpu=interpreter|singlecore|multicore|auto`
(CPU › Mode for this run), `testing.cpu_test=1` (CPU Test Program), the M5 switch `testing.title_test=1` (Title Mount Test) and `testing.cpu_test_clock=N` (seconds
of clock marks, 10 by default),
`testing.seconds=N` (the launcher closes itself after N seconds) and `testing.screenshot=1` (the last frame
to `cemu-screenshot.png`).

![Settings, Debug](frontend/settings-debug.png)

![Settings, Debug, Capability Dump](frontend/settings-debug-capability.png)

![Settings, Debug, CPU Test Program](frontend/settings-debug-cpu-test.png)

Title Mount Test (M5) runs once in the same way, after CPU Test Program, and is turned off and saved before
it starts. For each game in the list, Cemu mounts it as a game start does (`PrepareForegroundTitle`), and
the boot log gets its parts and every mount. A test title of `ps5/tests/titles` runs headless to its end;
any other game is only mounted and taken down again (the game start is M6's). The harness asks for it as
`testing.title_test=1` (TESTING.md §5.5a).

![Settings, Debug, Title Mount Test](frontend/settings-debug-title-test.png)

Graphics Test Program (M6) runs once in the same way, before the launcher, on the display: the graphics
test program (`ps5/tests/guest/gfx`, copied over FTP to `/data/cemu/tests/cemu-gfx-test.rpx`; never
packaged) draws its 2D and then its 3D scene on Cemu's renderer, and picture 60 of each is saved as
`gfx-2d.png` and `gfx-3d.png` in the title folder. Holding L1 and R1 at startup skips it. The harness asks
for it as `testing.gfx_test=1` (TESTING.md §5.8a).

Guest Crash Test runs once in the same way: the CPU test program with `crash=1`
(`ps5/tests/guest/src/crash_tests.c`), whose thread "crash test" reads a field at offset 0x18 of a null
pointer. Cemu maps nothing there, as on the PC, so the title stops, and the crash report in the boot log
shows the guest's side (TESTING.md §5.15). It is turned off and saved before the program runs, so the next
start is a normal one. Holding L1 and R1 at startup skips it. The harness asks for it as
`testing.guest_crash=1`.

![Settings, Debug, Guest Crash Test](frontend/settings-debug-guest-crash.png)

**Account**. The first row, Active account, opens the account's page; Network Service, Accounts and Saves
under it are for information (the service is chosen on the account's page). The page has the rows of Cemu's Account tab and account window, in Cemu's words
(`GeneralSettings2.cpp`, `wxCreateAccountDialog`), and each change is written to `account.dat` at once:

- Active account: Cross lists the accounts;
- Mii name: the profile name games show, at most 10 characters. Games read it from inside the Mii's data, not
  from the account's own name field, and Cemu's rename changes only the field: here both change, with the
  Mii's checksum;
- Mii: Cemu cannot draw or edit a face, and neither can the launcher. Cross picks a Mii file from any folder,
  USB drive or share (`.ffsd` or `.cfsd`: the Wii U's 96 bytes, its checksum checked) and gives the account
  its face and name. Square, twice, gives back the default one. Whether a game draws the face is not proven;
- Birthday, Gender, Email, Country (by name, where Cemu lists the codes);
- Network Service: Offline, Pretendo, or Custom when `network_services.xml` is in the config folder. It is kept for each
  account in `settings.xml`, as in Cemu. Nintendo's own service is not offered, since it has ended; an account that
  has it stored counts as Offline. Without what online play needs the row stays at Offline and says what is missing;
- Online play requirements: Cross picks a folder, and the files of the player's own Wii U are looked for in it and below it
  by their names: `otp.bin`, `seeprom.bin`, the certificates (of `sys/title/0005001b/10054000`) and an `account.dat` that is
  linked to a PNID. They are copied; the `account.dat`, which is not needed, becomes the active account, which keeps its id
  and so its saves. Files put in place by FTP count too (`otp.bin` and `seeprom.bin` in the data folder, the rest in the MLC).
  Nothing of this comes with Cemu PS5 and nothing is downloaded;
- Pretendo Network ID: Cross asks for the ID and its password and signs the active account in, so no `account.dat` from a Wii U is
  needed. The account takes the name, the Mii, the birthday, the gender, the country and the email of the Pretendo account, and its
  Network Service becomes Pretendo; its saves stay. Only Pretendo's account server is asked (the custom one when Custom is the
  service), and it gets the hash a Wii U makes of the password, never the password. That hash is stored in `account.dat`, as on a
  Wii U, and is enough to sign in: the file is private. Of the password being typed only the last character is shown. Square, twice,
  signs out: the ID and the hash leave the account's files. The first file before signing in stays as `account.dat.before-online`;
- Create new account (12 at most, as in Cemu) and Delete the active account, which asks first. Its saves
  stay in the MLC.

A game reads the account when it starts, so a change is there in the next one. The file before a change stays
as `account.dat.bak` and is put back if a save was cut short. An `account.dat` that cannot be read (damaged, or
another user's) is never written over: Cemu uses a default account in memory for that start and says so in
the log. Neither names nor addresses go into the log.

The first start asks for the account too, after the data folder's question and before the community patches: Create
Your Account, with the Mii name, the Mii, the birthday, the gender and the country. It sets up the account Cemu makes by
itself, so no second one is there, and each row is saved as on the page above. The last row ends it (Skip while nothing is
set, Done after that), and it never comes again. It also comes once in an installation from before, when its only account is
still as Cemu made it. It does not come while the data folder's drive is not there.

![The first start's account](frontend/start-account.png)

![Account settings](frontend/account.png)

![Online play is not set up yet](frontend/account-online-requirements.png)

![Signing in: the password](frontend/account-online-password.png)

![Signed in, and Pretendo is chosen](frontend/account-online-signed-in.png)

![The Mii name on the keyboard](frontend/account-name.png)

![Deleting an account](frontend/account-delete.png)

![Settings, Account](frontend/settings-account.png)

**Library › Saves** (M5). Library has two views, Games and Saves, switched with Left and Right (the pill
under the header). Saves lists each save in `mlc01/usr/save` (Cemu's save list): icon, name (or "not in
the game list" for a game that is not there), title ID, the accounts it holds by Mii name, its size and
when it last changed. A save whose game is not listed shows the icon kept in the save
(`meta/iconTex.tga`).

![Library, Saves](frontend/library-saves.png)

Cross on a save, or **Saves** in a game's menu (also for a game without a save yet), opens the game's **Saves** page
(`ui/SavesPage`, `frontend/SaveServices`, `saves/Saves`): each account's save with its size and date, the files all accounts share, and
Import Save.

- **Copy to Another Account** leaves the first one as it is. PC Cemu's Transfer moves it instead.
- **Export** writes PC Cemu's ZIP file (the save's files and `cemu_meta`) to a folder on the console or a USB drive. It never replaces a file. Network shares are only read, so they are not offered.
- **Import** takes such a ZIP file, a folder with a save's files, or a Wii U's backup (`<title ID>/<slot>/<account>`), from a network share too. A save of another game, or of the game from another region, is asked about first.
- **Delete** removes one account's save. With its last files the game's whole save folder goes; the game makes it again.
- Replacing and deleting ask first. A new save is written completely beside the old one and changes places with it then, so a full drive, a drive taken out, a damaged
  file or an app that ends leaves the old save. The accounts' own folder (`usr/save/system`) is not touched.

![A game's saves](frontend/saves.png)

![What can be done with one](frontend/saves-actions.png)

**While a game saves** (`saves/SaveWatch`) it is neither paused nor ended: the In-Game Menu opens and says that the game is saving, and the pause, Return to Library or Restart Game follows
as soon as the save is complete. The pages that need the paused game do not open until then; Resume goes back to the game.

**Game Information › Contents** (M5). The overlay shows Save data (its size, or none), and a Contents list:
each part the game has (base, update, DLC) with its version, format, path, and where Cemu mounts it
(`/vol/content` and the code folder, `/internal/current_title/code/`, or `/vol/aoc…`). The update and DLC lines replace the old Update and DLC
fields. Cemu mounts the first DLC only, so a second one is shown as "not mounted (Cemu mounts the first DLC
only)".

![Game Information](frontend/game-info.png)

**The inventory.** `ui/Settings.cpp` has one row per setting: its category, section and key, label,
description, choices, default, whether it takes effect at the next start, and where its words come from
(`exact` with Cemu's file:line, or `written`). The Settings screen is made from this table; the focused
row's description is shown in full below the rows, as Cemu shows a tooltip.

**The test** (`ps5/tests/settings/run-settings-test.sh WORK`, also run by `ps5/tests/run-host-tests.sh`)
builds `settings_dump` from the same `Settings.cpp` and checks it against the baseline
`ps5/tests/settings/inventory.json`. It fails when a setting of the baseline is gone (by section and key),
when a default or the number of choices changed, when an `exact` label is no longer Cemu's at its source
line, or when written words break the rule above (Title Case, sentence count, the opening verb, the
banned words, British spellings, the default's mark). Changed words are listed, not failed. `--bless`
writes a new baseline; the commit says what changed and why.

**Labels changed by this rule** (F-M1's words before):

| Before | Now |
|---|---|
| Header logo: "Whole image on a plate" / "Lettering only (crop; owner's approval pending)" | Header Logo: "Whole Image (recommended)" / "Lettering Only" |
| In-game menu button: "Options (Wii U + on the touch pad's right half)" / "Hold Options (a short press is the Wii U +)" | In-Game Menu Button: "Options (recommended)" / "Hold Options" |
| Clock: "24-hour" / "12-hour" / "Off" | Clock: "24-Hour (recommended)" / "12-Hour" / "Hidden" |
| Motion: "Full" / "Reduced" | Motion: "Full (recommended)" / "Reduced" |
| Descriptions: "The logo as supplied, on a rounded plate. Lettering only is a crop: not the default." and the like | One to three sentences in Cemu's voice (in `Settings.cpp`) |
| Controls: "Tabs / pages", "In game: menu", "In game: Wii U +", "In game: GamePad view" | "Tabs / Pages", "In-Game Menu", "GamePad + Button", "Screen Toggle" |
| System: "Library" | "Game List" (Cemu's name for it) |
| Emulation: "Cemu's settings": "Not yet in the launcher" | "Emulation Settings": "Cemu's Defaults" |

The stored values and their meaning did not change. F-M1's `[ui]` ini file is not read any more (nothing
had shipped with it).

## Folders: game paths, the MLC folder, network shares and the system files

Settings has a **Folders** category that works the way Crux2's Settings › Folders does: everything is
chosen from any folder, with a folder/file browser, an on-screen keyboard and a number pad. The launcher
(`ui/Folders.h`, `ui/Folders.cpp`) has no Cemu headers, so it reaches Cemu's game paths, the shares and
the file system through `IFolderServices`; the console implements it (`frontend/FolderServices.cpp`) and
the preview with a fake (`ps5/tests/ui-preview/FakeFolderServices.h`). The slow network work — testing a
share, finding servers, listing a server, listing a folder on a share, copying a system file in — is asked
for as a job and polled each frame, so the launcher never blocks. A job runs on a thread of its own
(`frontend/FolderJobs.h`); one that is cancelled, or still running when Settings closes, is let go: its
thread keeps its own state alive, finishes its blocking call and drops the result.

![Settings, Folders](frontend/settings-folders.png)

**Game Paths** opens Cemu's game folders (`GamePaths` in `settings.xml`, Cemu's own key). I add one by
walking into the folder and pressing "Choose This Folder"; a folder can be on the console, a USB drive or a
network share, and its sub-folders are scanned. Removing one (Square, pressed
twice) and adding one both ask Cemu to look for games again. **Custom MLC path** (Cemu's words, `GeneralSettings2.cpp`) opens the folder Cemu keeps its saves,
accounts and installed titles in (`mlc_path`); "Restore the default folder" clears it. A network share
cannot hold the MLC: choosing one is refused with a message and the browser stays open. A folder on a USB
drive is tried first with a small test file (written and removed); if it cannot be written, it is refused
too. If the MLC folder that was saved cannot be used at a later start (the drive is not plugged in, or an
older `settings.xml` names a share), the start uses the default MLC for that start only, says so in the
boot log (`init: the Custom MLC path ... cannot be used: ...`) and keeps the setting as it is. A new MLC
also reloads Cemu's accounts and save list.

![Game Paths](frontend/folders-game-paths.png)

**Data Folder** is where Cemu keeps its data, the way OGBox lets it be chosen (`storage/DataFolder`, after
OGBox's storage; `ui/DataFolderPage.cpp`; `frontend/DataFolderServices.cpp`). The first start asks for it,
also over an installation from before this page; Settings › Folders › Data Folder changes it later.

- The places: Console Storage (`/data/cemu`), each USB drive (`/mnt/usbN/Cemu`), Internal Storage and M.2
  Storage (`/mnt/extN/Cemu`), each with its free space, and "Another Folder..." with the browser. A network
  share is refused, and so is a folder Cemu cannot write in.
- In the data folder: `mlc01`, `cache` (Cemu's shader caches and the driver's), `graphicPacks`,
  `screenshots`, `dump`, `sdcard`, `cafeLibs`, `memorySearcher`, `keys.txt`, `otp.bin`, `seeprom.bin`,
  `shareddata.bin` and a `resources` folder the player added.
- Always in `/data/cemu`: `config/` (the settings and the controller and game profiles), `games/`,
  `network.cfg`, the title list's cache, the safety files, and `data-folder.txt`, which names the data folder.
- With data to move, the page asks: move it there, or use that folder as it is (empty, or with the Cemu data
  it holds). Data that is there already is renamed beside the moved data, not deleted.
- On one drive a move renames. To another drive it copies, with its progress and Circle to cancel, checks the
  free space first, and deletes the old copy only after every file is there, flushed and as large as its
  source, and `data-folder.txt` was written and read back. A cancelled copy goes on when the same move is
  begun again. A move cut off by a power cut is put back at the next start.
- It takes effect at once: the accounts, the titles, the saves, the keys and the graphic packs are read again
  from the new folder, and the next game's driver keeps its shader cache there. A Custom MLC path, game path or
  Community Patch Folder that pointed into the moved data follows it.
- When the folder's drive is not there at a start, the page says so: Try Again, Continue Without It (Console
  Storage until the next start, the choice kept), or another place. The same folder on another USB port is
  found by itself when only one drive has it.

![The first start's question](frontend/start-data-folder.png)

![Data Folder](frontend/folders-data.png)

![Move the data?](frontend/folders-data-question-there.png)

![Moving](frontend/folders-data-moving.png)

![The drive is not there](frontend/start-data-missing.png)

The **browser** starts from a list of places — Console Storage (`/data`), each USB drive (USB Drive 1 to 8,
`/mnt/usb0` to `/mnt/usb7`), Internal Storage and M.2 Storage (`/mnt/ext0`, `/mnt/ext1`) when the console
lets Cemu read them, each mounted share — and then walks folders, with "Choose This Folder" and "Up One
Folder" (Cross). A file picker (for the system files) lists files too. A folder on a share is read as a
job: the browser shows "Reading the folder..." until the server answers, and Circle leaves at any time.

![The browser's places](frontend/folders-browser-places.png)

![The browser](frontend/folders-browser.png)

![A folder on a share being read](frontend/folders-browser-reading.png)

![A folder on a share](frontend/folders-browser-share.png)

**Network Shares** opens the SMB and NFS shares (`network.cfg`, the virtual file layer's mounts). A share is
added or edited in a form — type, server, share/folder (an export for NFS), name, then user and password for
SMB or User ID (uid) and Group ID (gid) for NFS — and **Test Share** says whether Cemu can read it before it
is saved. As in Crux2, the server and the share need not be typed: **Find Servers** (Triangle, on every row
but Share / Folder) asks the local network for file servers and lists them, "NAS  (192.168.1.20, SMB and
NFS)" or "192.168.1.31  (NFS)"; the one picked fills the Server, and the Type too when it offers only SMB
or only NFS. On the Share / Folder row (Export for NFS), Triangle is **List the Shares** (**List the
Exports**): the server is asked, with the form's own user and password or the default account, and the share
or export picked fills the row, with a hint to add the games' folder after it (Games/WiiU). Each runs on a
thread ("working..."); Circle cancels it, and Circle on a list leaves it with nothing picked. Without a
server, the list says "Give the share's server first."; a server that answers nothing gets a sentence
saying so, and a server that cannot be reached the same words as Test Share. The **Default Share
Account** rows (User, and Password, shown as dots) cover SMB shares that have no account of their own; an
NFS share's uid and gid are the default account's, saved with the share. `network.cfg` holds passwords, so
it is written readable by the title only (mode 0600), and the boot log never shows a line of it that it
cannot read (only its line number).

![Network Shares](frontend/folders-shares.png)

![The add-share form](frontend/folders-share-form.png)

![The form for an NFS share](frontend/folders-share-form-nfs.png)

![The file servers found on the network](frontend/folders-server-pick.png)

![A server's shares](frontend/folders-share-pick.png)

![The share picked, and the hint](frontend/folders-share-picked.png)

Text is typed on an **on-screen keyboard** (a number pad for the NFS uid/gid): Cross types, Square deletes,
Triangle shifts, L1 switches between letters and symbols, the wide key at the bottom is Space, R1
confirms, Circle cancels. A field holds up to 255 characters; the count is shown at its right.

![The on-screen keyboard](frontend/folders-keyboard.png)

![The keyboard's symbols](frontend/folders-keyboard-symbols.png)

**System Files** opens the files Cemu uses: `keys.txt`, the four shared fonts, `otp.bin`, `seeprom.bin`
and the Wii U's four Mii files (`FFLResHigh.dat`, `FFLResHighLG.dat`, `FFLResMiddle.dat`, `FFLResMiddleLG.dat`).
Each is chosen from any folder (the console, a USB drive or a share) with the file picker and **copied
once** — `keys.txt`, `otp.bin` and `seeprom.bin` into the data folder, the fonts into the MLC's shared-font
title (`sys/title/0005001b/10042400/content`), the Mii files into the Mii title
(`sys/title/0005001b/10056000/content`; a file that does not begin as one is refused) — atomically (written to a temporary file, flushed to storage,
then put in place: a rename on the console, the move-aside on a USB drive's exFAT) and never written empty,
so the internal NVMe is written only when a file is actually picked or changed (the same bytes are not
written again). A `keys.txt` copied in takes effect at once: its keys are added to those Cemu knows and the
game folders are looked through again. Cemu's example key in the template does not count as a key.
**Restore** (Square) is offered only for a file this screen copied in (they are listed in
`system-files.txt` in the config folder), never for a file put in place another way, and it asks first:
Square again within four seconds deletes the copy. For `keys.txt` the commented template is written again
at the next start. `otp.bin` and `seeprom.bin` are used for online play only (Settings › Account, the
account's page, finds them too, with everything else online play needs).

Some titles crash without the Mii files. When not all four are there, those titles' Mii check is skipped at their start
(`src/platform/ps5/storage/MiiFiles.h`: the change Cemu's community patch for them makes, for the same versions only), so
they work before the Community Patches are downloaded too. With all four the check is left alone; the community patch,
on by default as in Cemu, still skips it until it is turned off.

![System Files](frontend/folders-system-files.png)

![The Mii files](frontend/folders-system-files-mii.png)

![Restore asks first](frontend/folders-system-files-restore.png)

**Search USB Drives** (`<Launcher><usb_drives>`, default Enabled) is the one Folders setting from the
inventory: when it is on, a folder at the top of each drive is scanned
for games alongside the game paths. As in Crux2, only a folder named `cemu`, `cemu-ps5`, `wiiu`, `wii u` or
`games` (any case) is scanned, never the whole drive; the boot log names each folder found (`init:`). The
console's internal and M.2 storage (`/mnt/ext0`, `/mnt/ext1`) are not searched: a folder there is added in
Game Paths. Off, a folder on a USB drive can still be chosen, and shares, downloads and USB devices work as with it on.

## Settings decided for the owner's open questions

- **Logo:** Home shows the square logo (ps5/art/cemu-button.png, made by ps5/tools/make-logo-art.py),
  with a soft glow in the theme's color that rises and falls every 4 s (General › Animated Logo, on by default).
  The banner in the same style (ps5/art/cemu-banner.png, by the same script, its letters cut from the wordmark
  ps5/art/cemu-ps5-logo.png) is on About and the splash screen, whole; there is no
  setting for it.
- **Home** (`ui/WiiUHome.cpp`): square glass
  tiles with the games' icons, five by three a page, the next page in sight; the chosen one in a frame of the theme's color with
  "Start" and its name in a bubble; a dock below (Library, Account settings, System Updates, Controllers,
  Folders, Settings, About). Down from the last row goes to the dock, Up or Circle back. Options opens a menu of what is not
  in the dock or is wanted quickly: Controllers, Phone GamePad, Add Games, Refresh Games, Color, Close Cemu. The
  corner shows the controller for the chosen game
  (`ui/ControllerArt.cpp`): the one of the game's own controllers (Game Settings); else the only one the game
  supports, by `drc_use` and `ext_dev_urcc` in its `meta.xml`; else what player 1 is set to. Shapes, icons and colours are drawn by this port; nothing is taken
  from the console's menu. `ps5/tests/ui-preview/run-preview.sh WORK` draws it.

![The menu](frontend/main-menu.png)

- **Theme:** there is one look, the Wii U Menu's, and General › Theme picks its color: White (the default), Dark, Blue,
  Green, Orange, Red, Pink or Purple. A theme is a `Palette` in `ui/Theme.cpp`: White is written out, Dark changes its greys,
  and each of the others is made from White and its accent colours (`MakeColoured`). The shapes are the same on every screen,
  the In-Game Menu and both keyboards: glass panels, rows and keys, a frame around what is chosen, the drifting shapes
  behind, the coloured buttons beside a page's title. The screens draw them through `look::` and `widget::` (`ui/Widgets.h`)
  only. A change shows at once. The themes of earlier builds (Cemu, Acrylic, Pill) are gone; a `settings.xml` that names
  one gives White, and their stored values are not used again.
  `ps5/tests/ui-preview/run-preview.sh WORK themes` draws every screen in every one.

![The themes](frontend/themes.png)

- **In-game menu:** Options, as in Crux2. The game's own + moves to the touch pad's right half and − to its
  left half. The other choice is Hold Options, where a short press of Options is the + button. The screen
  toggle is the In-Game Menu's second entry (M7). The
  launcher's hint bar has only what works on the row or screen shown.

## Known limits

- Runtime verified only on PC, in the software-rasterised preview. On the PS5 it is build verified (it
  compiles and links, on Cemu's VulkanRenderer from M3). It has run on the console since (`HISTORY.md`).
- The preview's rasteriser is not a GPU: colours and edges are close to, not identical with, what Vulkan
  will draw.
- The fonts are baked at the output scale once. Changing resolution needs a new atlas, so Display
  Resolution takes effect at the next start.
- The game's shared fonts (`resources/sharedFonts/Cafe*.ttf`) are Cemu's own Noto files, used by the games, not by the launcher.
- Text covers Latin, Latin-1, Latin Extended-A and general punctuation. Titles in Japanese, Chinese or
  Korean need a CJK font (F-M5).

## Play and the In-Game Menu (M6, built only)

Play (Cross on a home tile, the Play button of the home screen, Cross in the library) asks `ILaunchRequest` to start the
game. The launcher draws "Starting..." with the game's name for two frames, then its renderer is shut down
and `frontend/GameSession` starts the game on a new Cemu `VulkanRenderer` on the same display. Shader
compiling is Cemu's own (asynchronous by default), so the first start of a game can take longer: the panel
says so.

![Starting](frontend/home-starting.png)

While Cemu loads the game's stored shaders and pipelines, the TV shows the loading screen in the frontend's color: the game's own boot
picture, its name, what is being loaded in Cemu's words, a bar and the count. The GamePad's screen shows the game's GamePad picture. The
frontend draws it (`frontend/LoadingScreen.cpp`, `ui/WiiUInGame.cpp`) from what `LatteShaderCache.cpp` counts
(`Cafe/HW/Latte/Core/LoadingScreenPS5.h`); without the frontend the screen is Cemu's own.

![Loading shaders](frontend/loading-shaders.png)

The In-Game Menu button (Settings › Controls: Options, or holding Options) opens the In-Game Menu over the
game, drawn in Cemu's own overlay pass (and on Cemu's shader-loading screen while a game starts). It
opens only once something can show it: before the game's first picture or loading screen, the button does
nothing. Circle or the button again resumes; Return to Library shuts the title down and the launcher comes
back in the same process, on the tab Play was pressed on, with that game focused. From M7 the menu pauses
the game (below).

Return to Library waits for the game's GPU work to end, as Cemu does, because a GPU must never have its
work destroyed under it (RISKS R08). If the console's GPU stops answering (the boot log then says
`GPU: command buffer N not finished after 10 s` and is written to the title folder from then on), Return
to Library cannot finish either, and the only way out is the console's power button.

![The In-Game Menu](frontend/ingame-menu.png)

![The In-Game Menu with a real Wii U GamePad](frontend/ingame-menu-gamepad.png)

![More with a real Wii U GamePad](frontend/ingame-menu-gamepad-more.png)

**Save States** (the second tile) has six slots for the game. Cross saves to a slot, Square goes on from it, Triangle deletes it; what would lose something is asked once more. After a save the menu stays and says how it went; after a load
the game goes on at once. A state made with other Community Patches starts the game again with those, and the menu says so before it does. At the top right is what all the states of the game take together: they share what they have in common. A game's own saves are not touched, and a state fits only the version of Cemu PS5 that made it. What cannot be saved right now (a video, the software keyboard) is said in words. How it works:
[research/08-save-states.md](research/08-save-states.md).

![Save States](frontend/ingame-menu-states.png)

**Starting from a state.** Square on a game, **Save States**: the same six slots. Cross starts the game from one, Triangle twice deletes it. The game starts as always, with the Community Patches the state was made with, and before its own first
step the state takes its place. If the state is damaged, a message says so and the game starts from the beginning; if a patch it needs is gone, the game does not start and the message names the patch. The patches the player has chosen are not changed by it.

![Save States of a game that does not run](frontend/save-states.png)

**Save State Folder** (Settings › Folders; `frontend/StateFolder`, `storage/StateMove`) is where the states are kept: with Cemu's data as it comes, or in a folder of their own on the console, the M.2 drive, a USB drive or a network share. Choosing a
place moves them: all are copied first, then the new folder is the one in use, then the old copies are deleted; on one drive they are renamed. A game that has states in the new folder already keeps both, each where it was. A USB drive is found again on
another port. When the drive or share is not there, the pages say so and nothing is saved elsewhere. States on a share are read on a thread, so the page does not wait for it.

![Save State Folder](frontend/folders-states.png)

**Scan NFC tag/amiibo from file** (More; Cemu's words) lists the player's own tag files (`.bin`, `.dat`, `.nfc`) from Settings › Folders › NFC Tag Folder, `nfc/` in Cemu's data as it comes, folders first. Cross on a file closes the menu, and as the game goes on
the figure is held to the GamePad for a moment (Cemu: 1.5 s), so it is chosen when the game asks for one. If the game does not, a message says so. What a game writes to a figure is saved in its file. While a figure is on the GamePad no save state is made.

![Scan NFC tag/amiibo from file](frontend/ingame-menu-nfc.png)

![Return to Library](frontend/ingame-menu-return.png)

![Back in the library, the game focused](frontend/home-back.png)

When the game could not be prepared, its executable could not be loaded, its renderer could not be made,
or an error stopped its GPU thread, the launcher comes back with a message naming what happened; the boot
log is written out then (whatever Boot Log says) and the message points at it. The lines after that stay in
memory and are written at the next such moment or when the title closes, so one failed game does not turn
the rest of the session into a write per line.

![The message after a graphics error](frontend/home-back-message.png)

## Audio, the controllers, the pause and the keyboard (M7, built only)

**Settings › Audio** is Cemu's Audio tab in its words. The TV's and the Gamepad's rows carry their box's name
as a chip before the label, as Cemu's boxes do. The values are Cemu's own (`config.xml`: Latency,
TVDevice, TVChannels, TVVolume, PadDevice, PadVolume), so the settings Cemu reads are the ones shown. The
devices are "Default Device" (the console's output) and "DualSense Speaker" (the first player's pad);
Cemu's default leaves the Gamepad's sound Disabled. Volume moves 5% a press; Latency takes Cemu's steps
(12 ms each).

![Settings, Audio](frontend/settings-audio.png)

**Settings › Controls** starts with **Input settings**, Cemu's own window by its title. Its value is
player 1's emulated controller. **Phone GamePad** and **In-Game Menu Button** follow; the last one's description
says where the GamePad's + and - buttons are.

![Settings, Controls](frontend/settings-controls.png)

**Controllers** (this row, the dock's controller, and the first tile of the menu on Options) shows the four players side by
side, each with a drawing of what they hold (`ui/ControllerArt.cpp`; the shapes are mine), the player light and the DualSense. Cross on a
player, Left or Right to a picture, Cross: it is chosen, saved and in use. The pictures are No Controller, Wii U GamePad, Wii U Pro
Controller, Wii U Classic Controller, and the Wii Remote pointed at the TV, held sideways, or with a Nunchuck; a line under them says which button is
which. When nobody has the GamePad the page says so. The same choice is the first row of each player in the In-Game Menu's Controls.

![Controllers](frontend/controllers.png)

![A controller being chosen](frontend/controllers-choose.png)

**A Wii Remote on a DualSense.** Its motion is a real Wii Remote's: gravity where KPAD has it, turned a quarter when it is held
sideways. The pointer stays on the TV: turning the DualSense moves it, a finger on the touch pad puts it where it is, the right stick moves it
and R3 centers it. Shaking the DualSense shakes it. The right stick and R3 do this only while no button is mapped to them. A
MotionPlus gets the DualSense's gyro as Cemu gives it, which is not turned for a Wii Remote held sideways. A game that reads a Wii Remote's raw
acceleration or infrared camera itself (WPADRead) gets neither, as in Cemu.

**Real Wii Remotes** (tested on the PC with a made-up adapter and Remote; confirmed on a console on 2026-12-29 with a USB adapter that has an RTL8761B, `37ad:0600`: its firmware fetched and loaded, a Remote paired with SYNC and played with). Square on the Controllers page pairs one. The
Remote then goes through Cemu's own Wiimote code, so its motion, its pointer, its rumble, a Nunchuck, a Classic Controller and a Wii
MotionPlus are the real ones (its speaker stays silent, as in Cemu), and nothing of a DualSense's motion is mixed in.

- **What is needed.** A USB Bluetooth adapter with a CSR8510 chip (USB id `0a12:0001`), or with a Realtek RTL8761B (TP-Link UB500 `2357:0604` and `37ad:0600`,
  and most adapters sold today) or RTL8761C. The payload loader has to run, because a title in its sandbox cannot open USB devices.
  For the pointer, a sensor bar near the TV with power of its own.
- **Or a DolphinBar** (Mayflash W010; tested on the PC with a made-up one only), in mode 4 (its MODE button, light 4). It pairs the Remotes itself: SYNC on the bar, then SYNC on the Remote. It is a sensor bar too. Cemu keeps no key for it and cannot forget
  its Remotes. With a Bluetooth adapter plugged in as well, the adapter is used and the bar is only a sensor bar.
- **Firmware.** A Realtek chip needs a firmware each time it gets power. I do not ship it: the first time such an adapter is plugged in, Cemu downloads its two small
  files (45 KB for the RTL8761B) from linux-firmware, where Realtek publishes them, checks their SHA-256 and keeps them in the folder `bluetooth` of the data folder. After that no
  network is needed. Without a network the page says so, and Cemu tries again every half minute. Other chips that need firmware (MediaTek, Intel, other Realtek ones) are named by their id and not used.
- **Pairing.** Pair a Wii Remote searches for a minute. The red SYNC button under the battery cover pairs it for good: from then on any button of it
  connects it. Holding 1 and 2 connects it for this time only. Up to four.
- **Who gets it.** The player who had it; else the first player with a Wii Remote, one without a DualSense of their own first; else the next free player. It can
  be chosen by hand as a player's Controller, too. What is plugged into it becomes the player's within about a second. When it is switched off, the player's
  DualSense plays after five seconds, and the Remote has its place again when it is back. None of this is written to the player's profile.
- **What is written.** `wiiRemotes.xml` in Cemu's settings folder: the keys of the paired Remotes, when one is added or forgotten.
- **PS5 Bluetooth for Wii Remotes** is off, and while it is off the console's own Bluetooth chip is never opened. It uses that chip when no adapter is plugged in.
  It is an experiment: the system's driver and Cemu then read from the same chip, and each packet goes to one of the two. Cemu never resets the
  chip, changes none of its settings, and sends nothing to a device that is not a Wii Remote it called or paired. It can still take a packet that was the DualSense's: if the
  DualSense turns off meanwhile, it may not connect again until the console is restarted. The page says so before it turns it on. The chip is held only while a
  Remote is searched, connected, or waited for (two minutes).
- **When it is not sure** which of two Bluetooth controllers is the console's, Cemu uses neither and says so.
- **The pointer** (`input/RemotePointer.h`, `ui/Pointer.*`, `frontend/RemotePads.*`). A Remote moves a cursor on the launcher's pages, in the In-Game Menu and on the software keyboard. What it is on gets the focus; A chooses, B goes back, HOME opens the
  In-Game Menu, 1 and 2 are Square and Triangle, Minus and Plus are L2 and R2. A list that goes on moves when the cursor is at its edge. On Home, A held on a game carries it.
  - The sensor bar says where it points. Out of its sight for 1.5 s, the Remote's MotionPlus is turned on and moves the cursor on from there; 2 then puts it in the middle. With neither, the buttons still work.
  - While a page is over the game, the game gets no button of the Remote, and after it none that is still held.
- **Touch** (`Pointer::Touch`). The real GamePad's screen shows the pages, and a finger on it uses them: a tap is A on what it touches, also on a hint, an arrow and the Back corner. A slide to the
  side turns the page on Home, in the Library and in Settings; up and down goes through a list. On Home a finger that rests on a game for half a second picks it up. It follows the finger and stays
  where it is let go. Held at a side it turns the pages, every 0.9 s down to every 0.22 s the nearer the finger is to the edge; the same goes for a Remote's cursor. On the DualSense's
  touch pad, which shows nothing, a slide does what the D-pad does (on the pages above it turns them), a resting finger picks up the chosen game, and pressing the pad is Cross.
  The In-Game Menu and the software keyboard take both.

![A game carried with a finger](frontend/touch-carry.png)

![Real Wii Remotes: pairing](frontend/controllers-real-pairing.png)

![Real Wii Remotes: one connected, one paired](frontend/controllers-real-connected.png)

![Real Wii Remotes: a DolphinBar](frontend/controllers-real-bar.png)

![Real Wii Remotes: an adapter Cemu has no firmware for](frontend/controllers-real-firmware.png)

![Real Wii Remotes: an adapter whose firmware could not be downloaded](frontend/controllers-real-firmware-missing.png)

![Real Wii Remotes: the console's own Bluetooth](frontend/controllers-real-console.png)

![A player with a real Wii Remote](frontend/controllers-real-player.png)

**A real Wii U GamePad** (paired and played with on the console; **its own input and its picture outside of games are only tested on the PC**). It needs a USB Wi-Fi
adapter with a Realtek RTL8811AU or RTL8821AU chip: the console's own Wi-Fi cannot be its access point.

- **Pairing.** Controllers, Square, R1, then Cross. SYNC on the GamePad and the four symbols from the TV. It lasts two minutes at most. The GamePad belongs to one
  console at a time, so a Wii U has to be paired with it again afterwards.
- **After that** it connects by itself when it is turned on. Without a paired GamePad the adapter is not opened. When the GamePad joins and the key exchange comes to nothing twice in a row, the
  adapter is started again by itself, as a new start of the title would do.
- **In a game** it is the first player's Wii U GamePad alone: its buttons, sticks, touch and motion, the picture and sound of the GamePad, and vibration. The DualSense
  that was the GamePad plays as a Wii U Pro Controller of the last player who has none, until the GamePad is gone for five seconds or the game ends. HOME opens the
  In-Game Menu, + is the game's. Its microphone, camera and NFC reader are not used.
- **Its screen** shows what the TV shows in the menus. From a game's start until it draws there itself, also while shaders compile, it shows the game's own boot picture.
- **Whose firmware.** The adapter's chip needs a program of its maker's. Cemu gets it once from linux-firmware, checks it against a known SHA-256 and keeps it.
- **The pairing** (the addresses and the network's key) is kept in `config/gamePad.xml` and never written to the boot log.

![The GamePad's page](frontend/controllers-gamepad.png)

![Pairing: the four symbols](frontend/controllers-gamepad-pairing.png)

![Connected](frontend/controllers-gamepad-connected.png)

The code, from the air upwards: `gamepad/Rtl8821au` drives the adapter through `usb/`, `gamepad/Link` is the access point (WPS, WPA2, CCMP, DHCP and UDP, all in
software), `gamepad/Session` the conversation with the H.264 encoder (`PadEncoder`), `gamepad/Host` the thread that owns them, `frontend/RealGamePad` Cemu's end.
`ps5/tests/gamepad-link-hostap.sh` lets the GamePad's side of drc-hostap pair and connect with the access point; it needs a checkout of it.

The code: `input/bluetooth/RemoteHost` is the Bluetooth part (HCI, L2CAP and the two HID channels, no USB in it), `usb/` the USB devices, `input/WiiRemotes`
`WiiRemoteRadio` and `WiiRemoteBar` the thread that joins them, `src/input/api/Wiimote/ps5` Cemu's end, `frontend/RealRemotes` the settings file. One thread looks at `/dev` every
three seconds and sleeps otherwise.

**Triangle** opens Remap Buttons: every button of the emulated controller by Cemu's name (`blow mic`, `show screen`, `1`, `2`,
`home`), in the panels' boxes (D-pad, Left Axis, Right Axis, and Nunchuck while one is attached), each with a picture of
the DualSense's button. Under each stick are two **Invert** rows, up/down and left/right: the two mappings of that axis
change places, so Cemu's profile keeps it with no key of mine, and the pictures show what the stick does. A stick is
inverted when its "up" (or "left") is a direction that points the other way; with nothing mapped there is nothing to
invert. Default Mapping puts everything back, the inversion too. A Wii Remote without a Nunchuck has no stick to invert.

![Remap Buttons, the right stick inverted](frontend/controllers-inverted.png)

The buttons' pictures, here, in every hint and inside the sentences, are "PS5 Button Icons and Controls" by Zacksly
(CC BY 3.0) as a font, `ps5/resources/fonts/PS5Buttons.ttf`, which `ps5/tools/make-button-font.py` makes from the pack's
SVGs; every font of the interface has it merged in (`ui/Icons.h`).

While a real Wii U GamePad is what player 1 uses, the hints show its buttons instead (A, B, X, Y, L, R, ZL, ZR, + and -):
from when it connects until the first DualSense is used, and the other way round. They are my own drawings,
`ps5/resources/fonts/WiiUButtons.ttf` from `ps5/tools/make-wiiu-button-font.py`. Texts about the DualSense itself, such as
the mapping above, always show the DualSense's.

**Options** opens More Settings, a player's other rows. They have Cemu's labels (`InputSettings2.cpp` and the controllers' panels):

- Profile (Cemu's profile box): the named profiles of `controllerProfiles/`. Save As... types a name, Cross
  loads one for this player, Triangle saves over it and Square deletes it (each asks for a second press). A
  profile holds the emulated controller, the controllers and the mappings, and any player can load it. One
  made on a PC names controllers the console does not have, so it gets the player's DualSense and the default
  mapping. A name with a `.` is refused, because Cemu cuts it off there;
- Emulated controller: Disabled, Wii U GamePad, Wii U Pro Controller, Wii U Classic Controller, Wiimote,
  in the order and words of Cemu's list (`EmulatedController::type_to_string`). As in Cemu, a third Wii U
  GamePad is not offered: Left and Right skip it while two other players have one;
- Controller: the DualSense in that slot. Another one chosen in its place keeps the mappings and options;
- Second Controller (Cemu's "+"): one more DualSense for the same player. As in Cemu, each button of the Wii U
  controller belongs to one button of one of the two, not to both: a new one takes only what is not mapped
  yet, and a mapping is captured from whichever controller is pressed. Each mapping then names its DualSense.
  Taking one away gives its buttons to the one left. A DualSense that plays for one player gives no other
  player a default controller;
- for a Wiimote, the Wiimote panel's Extensions: MotionPlus and Nunchuck (Cemu's checkboxes; its Classic
  box is hidden in Cemu, and here too). They set Cemu's device type, which `controllerN.xml` keeps;
- Held Sideways, for a Wiimote without a Nunchuck: turns the D-pad and the motion. Mine: Cemu has no such setting; `controllerN.xml` keeps it as `<ps5_sideways>`;
- Rumble and Use motion, under an Options chip as in Cemu's Options box, once for each controller. A player who had no controller starts with
  both on, as the Wii U's controllers are; a saved player keeps what it has.

Each emulated controller has a default mapping on the DualSense. The Wii U GamePad, the Pro Controller and
the Classic Controller use Cemu's SDL layout: A on Circle, B on Cross, X on Triangle, Y on Square, + and − on
the touch pad's right and left halves. Cemu has no Wiimote default for a gamepad, so I made one: A on
Circle, B on R2, 1 on Square, 2 on Cross, + and − as above, and the Nunchuck's C on L1, Z on L2 and its
stick on the left stick. Without a Nunchuck the D-pad is turned for a Wiimote held sideways (the pad's up is
the Wiimote's right); with one it is upright. Attaching or removing the Nunchuck turns the D-pad too, if its
mapping is still the default, and so does Held Sideways. Home is not mapped: the PS button never reaches a game.

`blow mic` has no default: a game that listens hears the DualSense's own microphone (Settings, Audio, Microphone: Device),
opened only while the game has the GamePad's open. A button mapped to it works as well.

To capture a mapping, press Cross on it and press the button or move the stick to use, as in Cemu's
panel; Options, or 5 s with nothing pressed, cancels. Square clears a mapping. Circle leaves the page and
saves Cemu's `controllerProfiles/controllerN.xml` if something changed. A Disabled player's profile is
deleted. A player with no profile gets Cemu's default when a game starts: a Wii U GamePad for player 1, a
Pro Controller for each other connected DualSense.

![Controller 1](frontend/controllers-player.png)

![Controller 1 with a second controller](frontend/controllers-second.png)

![The named profiles](frontend/controllers-profiles.png)

![A mapping being captured](frontend/controllers-remap.png)

![The profile saved](frontend/controllers-saved.png)

![Controller 3, a Wiimote with its Extensions](frontend/controllers-wiimote.png)

![Controller 3, the Wiimote with a Nunchuck: the upright D-pad and the Nunchuck box](frontend/controllers-wiimote-nunchuck.png)

**The pause.** The In-Game Menu pauses the game while it is open, with a "Paused" chip. The cores stop, the
game's clock stops, the sound is silent, and the last picture stays. Resume carries on where the game
stopped. The PS button's menu over the game opens the In-Game Menu too, so the game is paused when the
player comes back. The second entry, Show the GamePad Screen (or Show the TV Screen), is Cemu's toggle
screen button.

![The In-Game Menu, the game paused](frontend/ingame-menu.png)

![The In-Game Menu with the GamePad's screen on the TV](frontend/ingame-menu-screen.png)

**The Wii U software keyboard.** When a game asks for text, the launcher's on-screen keyboard (the one
Settings › Folders uses) is drawn over the game instead of Cemu's ImGui keyboard:

- Cross types;
- Square deletes;
- Triangle shifts;
- L1 gives the symbols;
- R1 is done;
- Circle cancels.

The game sees no other input while it is up. The count is the game's own limit.

![The Wii U software keyboard](frontend/ingame-keyboard.png)

## Game Settings: a game's own settings (built only)

Square on a game › **Game Settings**, or the In-Game Menu › More › **Game Settings** while it runs. A game keeps
only what is set for it, as OGBox and Crux2 do it; every other row follows Settings, also when Settings changes later.

- A row that follows says so with the value it follows: "Use Global Setting (Stereo)", or "Default (45000 cycles)"
  where Settings has no such row and the value is Cemu's for that game. A row with the game's own value has a dot
  and stands in the accent colour.
- Left, right and Cross change a row from the value in use. **Triangle** puts a row back. **Square** twice removes
  everything of the game's own.
- Rows: Load shared libraries, Launch with gamepad view; CPU Mode, Thread quantum; Screen Layout with its position and size; Upscale filter; Async shader compile, Full sync at GX2DrawDone(), Shader
  multiplication accuracy; Latency, the TV's Device, Channels and Volume, the Gamepad's Device and Volume; **Own
  Controllers**, with Input settings for this game (it starts as a copy of everyone's). The game's community patches
  are its own already (the next entry of the same menu).
- In the game, these are used at once: Thread quantum, the screen layout, Upscale filter, Async shader compile, Full sync at GX2DrawDone(), Latency, both
  Devices, both Volumes and Own Controllers. Load shared libraries, Launch with gamepad view, Use Update, CPU Mode, Shader
  multiplication accuracy and the TV's Channels are read when the game starts and say Cemu's "You have to restart the game in
  order to apply the new settings." Which is which is measured: `ps5/tests/guest/run-settings-live.py` changes each one in a
  running title and looks at the picture, the sound and the emulated CPU before, after, and after a restart.
- Display Resolution, Refresh Rate and VRR are not among them: the video output is opened once, when Cemu starts,
  and keeps its mode until it is closed.
- Files, in `/data/cemu/config`: `gameProfiles/<title id>.ini` is Cemu's game profile (its keys as Cemu writes them);
  `gameSettings/<title id>.ini` has the game's own values of Settings under the names they have in `settings.xml`;
  `controllerProfiles/game-<title id>-controllerN.xml` its controllers. A file with nothing of the game's own in it is
  removed. Cemu ships profiles for some games (`gameProfiles/default`): those values are the "Default" there.
- While such a game runs, `settings.xml` keeps the values of Settings, whichever part of Cemu saves it
  (`CemuConfig::Save`'s `PS5_GLOBAL`). The boot log's `game settings:` line at each start lists what is the game's own.

![A game with two settings of its own](frontend/game-settings-own.png)

![Its own controllers](frontend/game-settings-controllers.png)

## The In-Game Menu, graphic packs and the GamePad's screen (M8, built only)

What has run on a console is in `HISTORY.md`; the pictures are the PC preview's, with made-up games and packs.

**The GamePad's screen on the TV.** In a console run, the In-Game Menu's GamePad screen showed black in
game. I found the cause on the PC with the graphics test program (a GamePad scene, `drc=1` and `drc=2`):
Cemu draws the TV's image only when the game sends a picture for the screen shown on it, and its swap then
presents a cleared image. A game that draws its GamePad picture every second frame (or not at all in a
scene) got a black image every second refresh (or all the time). The Wii U's scan buffers keep their last
picture, so now the screen shown keeps its last picture too (`LatteRenderTarget_ps5HoldScreen`), and while
the game has sent no GamePad picture yet, the TV's picture stays. The boot log says which screen is shown
and what each screen got (`screen:` lines, TESTING §5.16).

**The In-Game Menu** is laid out as Crux2's quick menu (Crux2 by Press5elect, which follows OGBox's, OGBox by
Press5elect). At the foot of the paused game: the game's name and how long it was played this time; a row
of tiles that are always there; NOW, what the game runs with; and More. The game stays paused while it is
open, as in M7. While a real Wii U GamePad is what the first player uses (the pages show its buttons then), the tiles
are alone and spread over the screen, three above three, and X opens More in their place; B goes back to them. The first
DualSense that is used brings the panels back.

- Tiles: **Resume**; **Screen** (the TV's or the GamePad's screen on the TV, as Cemu's toggle screen hotkey);
  **Phone GamePad** (the tile opens and shows the QR code a phone opens the GamePad's screen with; Cross again hides it, Square turns it
  off; the console takes screenshots itself, so Cemu's have no entry); **Community Patches**
  (this game's packs, below); **Return to Library**.
- NOW: the screen on the TV, the size the game renders at (and the game's own size when a pack changes it),
  the frame rate before the pause and the pacing, the graphic packs active, Cemu's CPU mode, the title ID.
- More, as it comes (Triangle chooses and orders its entries): **Game Settings** (this game's own settings: "Game Settings" below), **Screen Layout**
  (both screens on the TV, below; used at once), **Overlay**
  (Cemu's Overlay box: Position, Scale (100% is the size in Cemu's 1280x720 window, at any resolution), FPS, Draw calls per frame, RAM usage, VRAM usage; live; saved to
  `settings.xml` once on leaving the page), **Audio** (Cemu's TV and Gamepad Volume, applied at once as
  Cemu's settings window applies them; the game's own volume when it has one, else the one in Settings), **Controls** (Rumble and Use motion of each controller, saved to
  `controllerN.xml` once on leaving), **Save Boot Log** (`cemu-boot.log` written now), **Capture Frame** (below),
  **Restart Game** (the
  game is shut down and started again straight away; marked while a change waits for it).
- **Capture Frame** is for finding the cause of wrong graphics. The menu closes, the game goes on, and its next
  whole frame is recorded draw by draw (`vulkan/DrawCapture.cpp`) in `dump/captures/<n>/` of the user data folder.
  The picture stops while it is recorded; then a sentence over the game says how many draws and megabytes it
  has and where it is, for 10 s. The nine points it looks at closely are the screen's centre and the thirds
  around it, so what is wrong belongs in the middle of the screen. Nothing is made, written or slowed down
  until it is chosen. A menu whose More was chosen before this entry existed does not show it
  until Triangle turns it on (or Square brings More back as it comes). TESTING §5.20 has the steps.
- **Both screens on the TV** (Settings › Graphics › Screen Layout, a game's own, or More › Screen Layout). The default
  is Cemu's: one screen, and the Screen tile switches. The others show the TV's screen and the GamePad's side by side,
  one above the other, or the second one in a corner. The Screen tile, or the pad's screen button, makes them change
  places. Each keeps its shape; the rest is black. Until a game has sent a GamePad picture the TV's screen fills the
  TV. Each picture is drawn in its place as the game sends it, and a screen the game sends nothing for keeps its last
  one. There is no second display, so the game waits for the TV no more often. A game that draws both screens into one buffer
  shows the same picture twice while it is paused. Cemu's own on-console text screen (OSScreen) keeps one screen.
- **The touch cursor.** The whole touch pad is the GamePad's whole touch screen, in every layout. While a finger is on
  it and the GamePad's screen is on the TV, a ring shows where the finger is on it.
- Triangle chooses what More shows and in which order (Crux2's `bp_quick_layout.h`, ported as
  `ui/QuickLayout.h`): Cross shows or hides, left and right move, Square brings back More as it comes. The
  choice is kept in the launcher's config (`<Launcher><QuickMenu>`).
- Left out on purpose: Graphics API (the console has Vulkan only); Cemu's
  overlay rows CPU usage and CPU per core usage, because the PS5's `SystemInfo` answers zero for the
  process and core times, so they would always read 0%.

![The In-Game Menu](frontend/ingame-menu.png)

![The GamePad's screen on the TV](frontend/ingame-menu-screen.png)

![Screen Layout in the In-Game Menu](frontend/ingame-menu-layout.png)

![Community patches in the game](frontend/ingame-menu-packs.png)

![A preset that needs a restart](frontend/ingame-menu-packs-restart.png)

![Game Settings in the game](frontend/ingame-menu-profile.png)

![Overlay](frontend/ingame-menu-overlay.png)

![Audio](frontend/ingame-menu-audio.png)

![Controls](frontend/ingame-menu-controls.png)

![More, Restart Game marked](frontend/ingame-menu-more.png)

![Choosing what More shows](frontend/ingame-menu-edit.png)

![More as chosen](frontend/ingame-menu-more-chosen.png)

![Capture Frame](frontend/ingame-menu-capture.png)

![After a capture](frontend/ingame-captured.png)

![Return to Library](frontend/ingame-menu-return.png)

**Community Patches** are Cemu's (`GraphicPack2`): every `rules.txt` under the data folder's `graphicPacks`
(`/data/cemu/graphicPacks`, where Cemu's download puts them) and under each of Settings › Folders ›
Community Patch Folders (a USB drive, a share). A game's page lists its packs under Cemu's folders: Cross turns
a pack on or off, left and right change its presets, as Cemu's graphic packs window does, at once while the
game runs, a pack's replaced shaders included. A pack that redefines textures (a resolution) waits whole for the
game's restart: the page says so and Restart Game is in More. Restarting Cemu is not needed. It is in the game's options in the library
(Square on a game, Community Patches) and in the In-Game Menu.

- As in Cemu, a pack whose `rules.txt` says `default = true` is on until it is turned off, which
  `settings.xml` keeps (`disabled`). Every other pack is off until it is turned on (OPEN-QUESTIONS Q19).
- A 60 FPS pack sets a vsync of 120 Hz or more: the game is then paced at every refresh of 119.88 Hz
  instead of every second one (`gfxpack:` line).
- A resolution pack renders at its size: the boot log and NOW say both sizes (`gfxpack: the TV picture is
  1280x720, rendered at 2560x1440 (a graphic pack's resolution)`). 2160p packs cost the GPU four times the
  pixels of 1080p (RISKS R45).

![Community Patches in a game's options](frontend/context-menu.png)

![A game's graphic packs](frontend/graphic-packs.png)

![A preset changed](frontend/graphic-packs-preset.png)

![The description of the focused pack](frontend/graphic-packs-off.png)

![Community Patch Folders](frontend/folders-graphic-pack-folders.png)

![Settings › Folders](frontend/settings-folders.png)

**Download latest community patches** (the last row of a game's page, and Community Patches in System Updates) is
Cemu's download: it asks cemu.info where the latest release of the community's packs is (GitHub's
`cemu-project/cemu_graphic_packs`, else GitHub's API directly), compares its name with
`graphicPacks/downloadedGraphicPacks/version.txt`, asks Cemu's question before replacing packs downloaded
before, downloads the release into memory and extracts it. The extraction goes into a folder of its own,
which takes the place of `downloadedGraphicPacks` only once it is whole, so a failed or cancelled download
leaves the packs that were there. The connection is checked with Mozilla's certificate list
(`resources/cacert.pem`, the certifi package's, MPL-2.0). It never runs while a game does (Cemu's "Graphic
packs cannot be updated while a game is running."), and the packs are never in the package: their licence
(CC0) would allow it, but they hold game names (OPEN-QUESTIONS Q20).

The title also does it by itself, once a start, when the launcher is there and no page is open
(`IGraphicPacks::AutomaticUpdate`). With no packs downloaded it downloads them; later it only asks for the
latest release's name and downloads when that differs from the one installed, without Cemu's question. The
same release writes nothing. A line at the bottom says when a download begins and when the packs are ready or
updated, and whether packs that were on are gone (the boot log names them). Without a network nothing is
shown: it tries twice more, 20 s apart, and the boot log says why. A game that starts meanwhile stops the
download, and it is asked again when the launcher is back. The row in the menus still looks when chosen, and
shows the download when one is under way.

![The packs at the start](frontend/start-graphic-packs.png)

**System Updates** (the dock, and Settings › General) has three rows: Cemu PS5, Community Patches and What's New.

- **Cemu PS5** asks GitHub for this repository's releases (`updates/TitleUpdate.h`, after Crux2's updater: the same author's). A newer one is
  shown with its notes and downloaded after a yes: the ZIP is checked against `SHA256SUMS`, every entry is looked at before anything is
  unpacked, and the new files take the old ones' places by renames with a journal. A power cut in the middle is undone at the next start
  (`Recover`, before anything reads the title's files). Only the program's own files are replaced; the boot logs and what somebody put into the
  folder stay, and settings, saves and games are elsewhere. A file that the old version shipped and the new one dropped is removed
  (`resources/files.txt` lists what a version ships). Then the title has to be started again. The newest version can be installed again (Square).
- **At the start** the releases are asked once ("Automatically check for updates", Cemu's own setting and key, on), after the
  community patches; two more tries, 20 s apart. A line says when there is a newer version.
- **The dock's button** flashes and jumps while a newer Cemu PS5 waits, or once new community patches came, until System Updates is opened.
  With Motion on Reduced it only flashes.
- **What's New** reads the title folder's `CHANGELOG.md` (`ps5/CHANGELOG.md`; `updates/ChangeLog.h`). It opens by itself, once, at the first
  start of a newer version, with what came since the one that ran last (`SeenVersion` in the launcher's settings).
- **A release** is `Cemu-PS5-v<version>.zip` and `SHA256SUMS` (`ps5/tools/make-release-zip.py`, which says the order). A build of the same version
  without the release's tag is a developer build, and the release is offered to it.

![The dock](frontend/system-updates-dock.png)

![System Updates](frontend/system-updates-available.png)

![A newer version](frontend/system-updates-question.png)

![What's New](frontend/system-updates-changes.png)

![The download's row](frontend/graphic-packs-download-row.png)

![Cemu's question](frontend/graphic-packs-download-question.png)

![Downloading](frontend/graphic-packs-downloading.png)

![Done](frontend/graphic-packs-download-done.png)

![Settings › Graphics](frontend/settings-graphics.png)

### Phone GamePad

![Phone GamePad's row, opened](frontend/phone-gamepad.png)

![The In-Game Menu's tile, opened](frontend/ingame-menu-phone.png)

Settings, Controls, **Phone GamePad** (and the In-Game Menu's Phone GamePad tile): the GamePad's screen on a phone, whose touch
screen is then the GamePad's. Off by default. Pressed, the row opens, turns it on and shows a QR code; pressed again it closes and stays on, Square turns it off; the phone's camera opens the link and
the picture fills the phone held sideways. The TV keeps showing the TV's screen, and the DualSense its buttons.

- **The connection** is plain HTTP and a WebSocket on port 3312, in the local network only as the router keeps it
  (`src/platform/ps5/phone/PhoneServer.cpp`). The code carries a key after the `#`; without it nothing is shown and no touch
  is taken. **Make a New Key** (Triangle) lets every phone with the old code go. One phone at a time: the last one that connects.
- **The picture** is copied by the GPU to 854x480 (`vulkan/PadCapture.cpp`), read when the GPU is done, and compressed to
  a JPEG on a thread off the game's cores. Nothing waits: a phone that is slow gets fewer pictures, not later ones. Without a
  phone nothing is copied or compressed.
- **JPEG, not H.265.** Measured on one PC thread with a detailed 854x480 picture: H.265 19.3 ms, longer than a picture lasts
  at 60 a second; H.264 2.3 ms; JPEG 1 to 3 ms. I found no H.265 encoder of the console's that a title can use, and
  browsers decode H.265 with a low delay only on HTTPS pages. The messages carry their type, so another format can be added.
- **Touch** (`phone/PhoneTouch.h`): one finger. The touch pad and the phone share the GamePad's one touch point; the one
  touched first has it until it lets go. A phone that leaves, the In-Game Menu and the software keyboard let go of it.
- **Boot log:** the `phone:` lines, once a minute while a phone is there: pictures a second, their size, the time to
  compress them and until the phone shows them.
- **Limits of a page without HTTPS:** the phone's screen can dim when it is not touched for a while (the setting is the
  phone's), and there is no motion. On an iPhone the browser's bars go away with Add to Home Screen.

### Shader Caches

![A game's Shader Caches](frontend/shader-caches.png)

Square on a game, **Shader Caches**: how many shaders and pipelines Cemu has cached for the game, and two actions.

- **Download shader caches** asks [chriztr's collection](https://chriztr.github.io/cemu_shader_and_pipeline_caches/) for
  the game's title ID, says how large its caches are, and downloads and installs them after a Yes. The same download runs by itself
  before a game starts, when the collection has caches that were not installed before. No cache is part of the package.
- **Remove shader caches** is Cemu's own (its game list's menu): the game's cached shaders, pipelines and SPIR-V.

How the install works:

- What the console cached before stays. Cemu's guide extracts the archive over the player's files; here the entries only
  the download has are added (`shadercache/CacheInstall.h`).
- Each of the two files is written once, beside the old one, and renamed over it. A failed or cancelled install changes
  nothing.
- Only the exact title's caches are taken. Cemu puts the title ID into both files' versions, so another region's cache
  would be thrown away by Cemu at the start.
- The collection's version (its ETag) is kept in `<title id>_download.txt` beside the caches. The same one is not
  downloaded twice.
- The next start of the game compiles everything new once. The largest cache of the collection has 54,145 pipelines, so
  this can take minutes. Later starts take the result from the driver's cache.
- Boot-log lines start with `shadercache:`; the `[cache]` line of the next start says how many were compiled and how long
  it took.

### Mods

![A game's Mods](frontend/mods.png)

Square on a game, **Mods**: files that take the place of the game's own. Cross turns a mod on or off, L1 and R1 move it up and down,
Square deletes it after a question. Two mods with the same file: the one higher in the list wins, and the line below the list says how many
files that are. A change counts from the game's next start.

- **Add Mod...** opens the browser of Settings › Folders: a mod's folder or its ZIP file, on the console, a USB drive or a share. It is copied
  into the data folder (`mods/<title id>/<mod>/`) beside the others and gets its name only once it is whole; a copy that fails or is
  cancelled leaves nothing.
- **What a mod is:** a folder with `content`, `aoc` (add-on content) or `code` in it, however deep it lies in what was chosen. A download with a
  `rules.txt` is a graphic pack and goes to `graphicPacks`, where Community Patches lists it. Refused with the reason: a whole game,
  a mod for another title ID, a ZIP with a password, a mod that is there already, a drive without the room.
- **By hand:** a folder put into `mods/<title id>/` over FTP is on at the next look. `mods.txt` there has the order and what is off.
  The layout of SDCafiine is read too (`sdcard/wiiu/sdcafiine/<title id>/<mod>/`); those are off until turned on.
- **How the game sees it:** Cemu's own file redirection (`fscDeviceRedirect`), which graphic packs use. A mod's file wins over a graphic pack's.
  The game's own files are never written.
- **Programs** (`.cemod`) are listed here too: the next section. A bare `.wps` is not taken: it needs the package around it that names its game.
- The boot log's `mods:` lines name each mod in use with its files, and the In-Game Menu shows how many are on.

### Mods that are programs (`.cemod`)

![Allow This Mod?](frontend/mods-cemod-allow.png)

A `.cemod` package holds a program for a game: a Wii U plugin (WUPS, `plugin.wps`), a trusted program or an isolated one (`mod.elf`), with a `manifest.json` that names
its titles and what it asks for. The code that reads and runs them is CemuExtend's (MPL-2.0, commit 4792e9f; `ps5/notices`), changed where the console needs it.

- **Add Mod...** takes the file as it takes a ZIP file. It is checked first (its structure, limits, title IDs, and its Ed25519 signature when it has one) and refused with the
  reason. It is copied to `mods/<title id>/<name>.cemod`, and it is **off**.
- **Allow This Mod?** comes when it is turned on: its name, version, author and description, and one line for each thing it asks for. Circle leaves it off. The answer is kept in
  `mods/<title id>/cemods.txt` with the SHA-256 of the package and what it asked for. Another build of the mod, or one that asks for more, is a question again; until then the row
  says *Not Allowed* and the game starts without it. Permission is for all of it or none.
- **When a game starts,** each package that is on is read once, compared with the answer, and started. One that is broken, made for another version of the game, or that fails is
  left out, and the game goes on. The boot log's `cemod:` lines and the line below the list say what happened. When the game ends the mods are ended first, with at most five
  seconds for it.
- **With none turned on** the core takes no other path: each hook is behind one flag that is set at the game's start.

What a mod can have:

| | |
|---|---|
| Wii U plugins | WUPS 0.7.1, 0.8.1, 0.8.2, 0.9.0 and 0.9.1: hooks, replaced functions of the game and the system, its configuration and storage, a memory pool of its own (32 MB of the game's heap) |
| Aroma's modules | `homebrew_functionpatcher`, `homebrew_memorymapping`, `homebrew_notifications` (Cemu's own messages), `homebrew_wupsbackend` |
| Trusted programs | one instruction of the game's program is replaced, found by the program's checksum; up to 4 MB in all beside the game's code |
| Isolated programs | memory of their own, up to 1,000,000 instructions and 1 ms a picture (a quarter of a second for its start and its end), run by the interpreter; a fault stops the mod and not the game |
| Services (`cemuextend` library) | the log, its own configuration and files, the GamePad's buttons read and pressed, diagnostics, the frame rate read, HTTP and HTTPS |
| Network | only when it asked for it and was allowed; certificates are always checked |

**Not there** (the mod gets the interface's "not supported", or "permission denied" when it did not ask): the clipboard, the window, a mouse, a keyboard and its text, screen
capture, the microphone, media, web pages (packages of version 4 run, their pages are not shown), and setting the frame rate.

### Game Update

![A game's update](frontend/update-question.png)

Square on a game, **Game Update**: the newest update Nintendo's servers have for it, offered with its version, its size and what it
replaces, then downloaded and installed into the MLC folder. It works without a Wii U's account files: the list of an update's contents
and its ticket are given to anyone. Games and DLC are bought, so they are not here. Cemu's own Download Manager signs in with those files.

- **Checked:** the servers send over plain HTTP, to the console too. The list is signed; I check the signature up to Nintendo's
  certificate, whose key I know by its hash, and every file against the list, block by block through all four levels of hashes.
- **Written once:** each block is decrypted, checked and written to its file as it arrives (`updates/Package.*`). Cemu keeps the encrypted
  files, reads them again to check them, then writes them out. A content that only repeats the game's files is not downloaded.
- **Broken connections** go on where they were, six tries without a byte before it gives up. The page stays open while it downloads;
  Circle, a game's start or closing Cemu ends it, and the next time it starts over.
- **The older update stays** until the new one is whole and Cemu can read it (`usr/update_download` in the MLC folder until then).
- Not with the MLC folder on a network share. The boot log's lines start with `update:`.

## Next (F-M2..F-M5)

- **F-M2 (with M2):** run `CemuLibrary` on the started core (done, built only); sort, search and favourites.
- **F-M3 (with M3):** done, built only: the launcher loop on `VulkanRenderer` at the display's rate, a
  Vulkan `ITextureHost`, the pad hub opened, the ImGui bump.
- **F-M4 (with M6):** done, built only: the launch and handover, the error message, the In-Game Menu (Resume,
  Return to Library). Left for later: quick save, the screen toggle and GamePad view in the menu.
- **F-M5 (with M7):** done with M7, built only: Audio, Input settings, the pausing In-Game Menu with the
  screen toggle, and the software keyboard. Left for later: the other emulation settings, the game profile
  editor, Manage Updates, CJK text and profiling.
- **M8:** done, built only: the GamePad's screen keeps its last picture, the In-Game Menu laid out as Crux2's
  with More chosen and ordered, Game Settings, Overlay, Audio, Controls, Save Boot Log, Capture Frame, Restart Game
  and Phone GamePad; Cemu's graphic packs, Community Patch Folders and the community download. The composite
  layouts and the touch cursor came on 2026-12-22.
