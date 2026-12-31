# Cemu PS5

<img width="1280" height="640" alt="cemu-ps5-banner-A-1280x640" src="https://github.com/user-attachments/assets/cb677ac5-698a-4329-9b5d-a405b05889c1" />

Cemu PS5 is an unofficial port of [Cemu](https://github.com/cemu-project/Cemu), the Wii U emulator, packaged as a native homebrew title (`PPSA99250`) for jailbroken PlayStation 5 consoles. The port is developed by **Press5elect**.

<img width="3840" height="2160" alt="Cemu PS5_20261226050453" src="https://github.com/user-attachments/assets/8c4a07d8-5d28-4bee-ac5f-884bbb61aedb" />


## Download

Get Cemu PS5 from the project's [GitHub Releases](https://github.com/Press5elect/Cemu-PS5/releases) page. Each release provides a ZIP package and its `SHA256SUMS` checksum file.

> **Free and distributed here.** Cemu PS5 is free. This GitHub repository and its Releases page are the only official distribution sources. Do not pay for copies or download packages from unofficial mirrors.
>
> **No games or system files are included.** This project does not distribute games, title keys, console system files or firmware. Use your own legally obtained game data and backups that you have created yourself.
>
> **Report port-specific issues here.** This is an independent port. The Cemu team does not develop or support Cemu PS5; please use this project's [issue tracker](https://github.com/Press5elect/Cemu-PS5/issues) for problems with the PS5 version.

## Overview and compatibility

Cemu PS5 is experimental. Compatibility and performance vary by game. Some titles run well, while others may have performance drops, graphical glitches, audio problems or crashes. Demanding games may not maintain full speed at 4K. Shader compilation can also cause stutter, particularly during the first minutes of gameplay.

The Wii U's PowerPC code is translated for the PS5's processor by Cemu's multi-core recompiler. Graphics are rendered through Cemu's Vulkan renderer and RADV, Mesa's Vulkan driver, which is included with the title.

The following table distinguishes features that have been used on a PS5 from those that have only been tested on PC or have not yet been confirmed on console.

| Status | Features |
| --- | --- |
| **Used on a PS5** | Games loaded from network shares; Community Patches; 4K rendering; downloaded shader caches; 120 Hz output; start-up sounds; the GamePad screen displayed on a phone with touch input; motion aiming; Return to Library; a real Wii U GamePad through a USB Wi-Fi adapter; real Wii Remotes through a USB Bluetooth adapter or a DolphinBar; save states; Remap Buttons; Game Update; mods. |
| **PC-tested only or not yet confirmed on PS5** | Amiibo from files; microphone input; inverted sticks; `.cemod` packages; VRR; updating Cemu PS5 from System Updates. |
| **Not available** | Online play. |

This list reflects the status described by the project documentation. Features in the second row should not be assumed to work on a PS5 until they have been tested there.

## Getting started

### 1. Install Cemu PS5

Extract the release ZIP and copy the `PPSA99250` folder to `/data/homebrew/` on your console.

To update, replace the existing `PPSA99250` folder with the one from the new release. Your games, saves and settings are stored separately and are not removed by replacing the application folder.

### 2. Launch and choose a data location

Start Cemu PS5 from your homebrew launcher. On first launch, the application asks where to store its data. You can use the console's storage, a USB drive, extended storage, M.2 storage or a folder you choose.

The first-run setup also lets you create an optional emulated account profile. Its name, Mii, birthday and country are the details that Wii U games will see; all of these fields are optional.

You can move the data location later through **Settings > Folders > Data Folder**.

### 3. Add your games

The default game directory is:

```text
/data/cemu/games/
```

You can add or change game locations under **Settings > Folders > Game Paths**. Games can be stored on:

- The PS5's internal storage, extended storage or M.2 storage.
- A USB drive. Cemu PS5 automatically checks top-level folders named `wiiu`, `wii u`, `games`, `cemu` or `cemu-ps5`.
- A computer or NAS using an SMB or NFS network share. Use **Settings > Folders > Network Shares** to discover and configure available servers.

**Storage access note:** USB drives, extended storage and M.2 storage require the payload loader (`elfldr`, port `9021`) to be running when Cemu PS5 starts. So do USB adapters for a real Wii U GamePad or Wii Remotes. Other application features remain available without the loader.

### 4. Start a game

Select a game in the library and press **CROSS**. If a matching shader cache is available, Cemu PS5 downloads it before launch. The emulator then builds any remaining shaders. The first launch is usually the longest.

## Supported game formats

| Format | Requires a key? |
| --- | --- |
| Extracted game directory containing `code`, `content` and `meta` | No |
| `.wua` | No |
| Installable package containing `title.tmd`, `title.tik` and `.app` files | No |
| Wii U homebrew (`.wuhb`) | No |
| Disc image (`.wud`, `.wux`, `.iso`) | Yes. Provide your disc's key in `keys.txt` or in a `.key` file beside the image. |

To add `keys.txt` or optional Wii U system files, open **Settings > Folders > System Files** and select the folder containing them. Optional files include the Wii U shared fonts, Mii files, `otp.bin` and `seeprom.bin`.

Most games do not need these system files. Cemu PS5 includes font replacements, and games that check for Mii files can start without those files being supplied.

## Using the interface

### Library navigation

| Button | Action |
| --- | --- |
| **CROSS** | Start the selected game. |
| **SQUARE** | Open the selected game's options. |
| **TRIANGLE** | Show the selected game's details. |
| **CIRCLE** | Go back. Hold it on Home to close Cemu PS5. |
| **DOWN** from the last library row | Open the dock: Library, Account settings, System Updates, Controllers, Folders, Settings and About. |
| **OPTIONS** | Open the quick menu for controllers, Phone GamePad, adding or refreshing games, menu colour and closing the application. |

### In-game menu

Press **OPTIONS** during gameplay to pause the game and open the **In-Game Menu**.

<img width="3840" height="2160" alt="Cemu PS5_20261226050505" src="https://github.com/user-attachments/assets/0b351587-0d15-4152-a382-11eccf471617" />




The menu lets you switch the TV output between the TV and GamePad screens, display the connection code for Phone GamePad, make and load save states, manage Community Patches and return to the library.

The **More** section provides access to the current game's settings, screen layout, on-screen overlay, volume, controllers, amiibo from files, boot log and Restart Game. Press **TRIANGLE** to choose which items appear in More.

## Controllers

By default, the first connected DualSense is mapped as a Wii U GamePad. Additional connected DualSense controllers are mapped as Pro Controllers.

The Wii U button layout is preserved:

| Wii U button | DualSense button |
| --- | --- |
| A | CIRCLE |
| B | CROSS |
| X | TRIANGLE |
| Y | SQUARE |
| + | Right half of the touch pad |
| − | Left half of the touch pad |

The DualSense touch pad also acts as the GamePad's touch screen. Its motion controls are used for GamePad motion, and its microphone is available to games that request microphone input.

To use **OPTIONS** as the + button instead, open **Settings > Controls > In-Game Menu Button** and configure the In-Game Menu to open when OPTIONS is held.

### Controller configuration

Open **Controllers** from the dock to configure up to four players. Each player can use a Wii U GamePad, Pro Controller, Classic Controller or Wii Remote configuration. Wii Remote modes include pointing at the TV, sideways orientation and use with a Nunchuk.

Additional controller options include:

- **DualSense as a Wii Remote:** rotate the controller to point and shake it to perform shake actions.
- **Remap Buttons:** press **TRIANGLE** to open the button-remapping page. Buttons are shown together, and each stick can be inverted.
- **Profiles and accessories:** press **OPTIONS** to configure profiles, a second controller for the same player, rumble and motion controls.
- **Real Wii Remotes and a real Wii U GamePad:** press **SQUARE** to open their pairing pages. See below.

Some games can use a custom controller configuration. Set this under **Game Settings > Own Controllers**.

### Real Wii U GamePad

A real Wii U GamePad can be used as player 1's controller. It shows the GamePad picture and plays its sound, and its buttons, sticks, touch screen, motion controls and vibration work. This feature is experimental.

You need a USB Wi-Fi adapter with a **Realtek RTL8811AU or RTL8821AU** chip, because the PS5's own Wi-Fi cannot be used for this. The payload loader must be running when Cemu PS5 starts. Cemu PS5 downloads a firmware file for the adapter once, so the console must be online the first time.

To pair it:

1. Open **Controllers**, press **SQUARE**, then **R1**, then **CROSS**.
2. Press the **SYNC** button on the GamePad.
3. Enter the four symbols shown on the TV.

After that, the GamePad connects by itself when you turn it on. A GamePad belongs to one console at a time, so it must be paired with your Wii U again before you can use it there.

- **HOME** opens the In-Game Menu. **+** and **−** go to the game.
- In the menus, the GamePad shows the same picture as the TV. Tap to select, slide to turn pages, and hold a game to move it on Home.
- The DualSense that was the GamePad becomes a Pro Controller for another player.
- The picture becomes coarser and slower when the GamePad is far from the adapter.
- Its microphone, camera and NFC reader are not used.

### Real Wii Remotes

Up to four real Wii Remotes can be used, with their own motion, pointer and vibration, and with a Nunchuk or Classic Controller attached. This feature is experimental. The payload loader must be running when Cemu PS5 starts.

Connect them in one of two ways:

- **USB Bluetooth adapter** with a **CSR8510, Realtek RTL8761B or Realtek RTL8761C** chip. Open **Controllers**, press **SQUARE** and choose to pair a Wii Remote, then press the red **SYNC** button under its battery cover. After that, any button on the Wii Remote connects it. The Realtek chips need a firmware file, which Cemu PS5 downloads once, so the console must be online the first time. The pointer also needs a separately powered sensor bar.
- **Mayflash DolphinBar** in **mode 4**. Press **SYNC** on the bar, then on the Wii Remote. The bar is also the sensor bar.

A Wii Remote also works in the menus: point to select, **A** to choose, **B** to go back, and **HOME** for the In-Game Menu.

The PS5's built-in Bluetooth can be enabled as an alternative, but it is disabled by default. Cemu PS5 explains the risk before allowing you to enable it.

### Phone GamePad

Phone GamePad displays the Wii U GamePad screen on a phone while the TV continues to show the TV screen. You can keep playing with the DualSense and use the phone's touch screen as the GamePad's touch screen.

To connect:

1. Open **Phone GamePad** from the In-Game Menu.
2. Scan the displayed code with your phone's camera.
3. Open the page on your phone. No additional app is required.

The phone and PS5 must be connected to the same network. Phone GamePad uses plain HTTP rather than HTTPS, so use it only on a network you trust.

## Settings

The default settings favour accuracy over visual enhancement. Optional image-altering features are disabled until you enable them. Settings inherited from Cemu retain Cemu's names, with explanatory text available alongside the options.

| Section | What it controls |
| --- | --- |
| **General** | Menu colour (White, Dark, Blue, Green, Orange, Red, Pink or Purple), clock, motion and CPU mode. |
| **Graphics** | Display output up to 2160p, 60 or 120 Hz, VRR, TV and GamePad screen arrangement (side by side, vertical or picture-in-picture), FSR1 upscaling and shader compilation behaviour. |
| **Audio** | TV audio, GamePad audio (including output through the DualSense speaker), microphone input and game start-up sounds. |
| **Controls** | Controller configuration, real Wii Remotes and Wii U GamePad, Phone GamePad and the In-Game Menu button. |
| **Folders** | Game paths, data location, network shares, USB drives and system files. |
| **Debug** | Boot logs and diagnostic tools. Change these settings only when troubleshooting or when following specific instructions. |

**Game Settings** are available by pressing **SQUARE** on a game or through **More** in the In-Game Menu. They override the global settings for that game; other games continue to use the values in Settings.

## Game enhancements and additional features

### Community Patches

Community Patches are Cemu's community graphic packs. Depending on the game, they can provide higher resolutions, 60 FPS options, fixes and other enhancements.

Patches are downloaded on first launch and kept up to date. Each game lists the patches available for it. Patches that Cemu enables by default are enabled automatically; other patches can be selected manually.

**For 4K rendering, enable the game's resolution patch.** Changing Display Resolution by itself only scales the rendered image; it does not make the game render at a higher internal resolution.

### Save states

Open **Save States** in the In-Game Menu to save a game at any point and continue from there later. Each game has six slots. To start a game from a state, press **SQUARE** on it and open **Save States**. This feature is experimental.

A state loads only in the version of Cemu PS5 that made it, so keep using the game's own saves as well. States can be large; **Settings > Folders > Save State Folder** lets you keep them on another drive or a network share.

### Amiibo

To use an amiibo from your own tag file, put the file in the `nfc` folder of the data folder, or choose another folder under **Settings > Folders > NFC Tag Folder**. When the game asks for one, open **More > Scan NFC tag/amiibo from file** in the In-Game Menu.

### Shader caches

Before a game starts, Cemu PS5 checks [chriztr's shader and pipeline cache collection](https://chriztr.github.io/cemu_shader_and_pipeline_caches/) and downloads a cache when a matching one is available and has not already been downloaded. Shaders compiled locally on your console are retained.

To view or remove a game's caches, press **SQUARE** on the game and open **Shader Caches**.

### Mods

Use **SQUARE > Mods > Add Mod...** on a game to add a folder or ZIP containing replacement game files, or a Cemu Extend `.cemod` package. The original game files are not modified.

A `.cemod` package can execute code. It remains disabled until you have reviewed what it requests and explicitly allowed it. Only enable packages from sources you trust.

### Game updates

The **Game Update** option, available through a game's **SQUARE** menu, downloads the latest update for that title from Nintendo's servers, verifies it and installs it. It does not download games or DLC.

## Where Cemu PS5 stores data

- **Settings and controller configuration:** `/data/cemu/config`
- **Application data folder:** `/data/cemu` by default, unless you selected another location. This folder contains saves, installed titles (`mlc01`), caches, save states, Community Patches and mods.

The application folder at `/data/homebrew/PPSA99250/` is separate from your game data. Replacing the application folder during an update does not replace the data folder.

## Reporting a problem

Before reporting a game issue, test it with default settings and with Community Patches and mods disabled. This helps establish whether the problem is caused by the port, a patch, a mod or a custom setting.

Then open an issue in the [Cemu PS5 issue tracker](https://github.com/Press5elect/Cemu-PS5/issues) and include:

1. What happened and the steps needed to reproduce it.
2. The game's **title ID** (shown in the In-Game Menu) and game version.
3. Your Cemu PS5 version (shown in About), PS5 firmware version and homebrew launcher.
4. The game's `cemu-boot.log`, normally located in the title folder under `/data/homebrew/PPSA99250/`.

After a crash, the boot log is saved automatically. If the game did not crash, choose **More > Save Boot Log** in the In-Game Menu. Copy the log before launching Cemu PS5 again; the previous run is retained as `cemu-boot.previous.log`.

For graphics issues, include a photo or screenshot where possible. Review logs before posting them because they may contain folder names and network share details. **Never attach or link game files, title keys or system files to an issue.**

## Building from source

The documented build environment requires Linux, clang, LLD, CMake, Ninja and Python 3 with Pillow. The following PS5 development repositories should be checked out alongside this repository:

- [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK) — toolchain and platform layer.
- [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) — link recipe and packaging tools.
- [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa) — Vulkan driver source.

Run the following commands from the repository root:

```bash
git submodule update --init dependencies/imgui dependencies/ZArchive dependencies/Vulkan-Headers
ps5/tools/bootstrap.sh              # Check what is missing; does not change the machine.
ps5/tools/build-radv.sh release     # Build RADV with the project's patches from ps5/patches.
ps5/tools/build.sh                  # Build the title into dist/PPSA99250/.
ps5/tests/run-host-tests.sh         # Run tests that do not require a console.
```

`ps5/deps.lock` pins the dependency revisions. Port-specific code is located in `src/platform/ps5` and `ps5`. Changes made to Cemu source files are marked with `PS5:`.

For standard Cemu builds on Windows, Linux or macOS, use the [upstream Cemu repository](https://github.com/cemu-project/Cemu).

### Developer documentation

| Document | Description |
| --- | --- |
| [History](ps5/docs/HISTORY.md) | Changes and how each change was tested. |
| [Testing](ps5/docs/TESTING.md) | Test coverage and console testing procedures. |
| [Frontend](ps5/docs/FRONTEND.md) | Frontend pages and settings in detail. |
| [Architecture](ps5/docs/ARCHITECTURE.md) | Port architecture and build structure. |
| [Roadmap](ps5/docs/ROADMAP.md) | Completed work and planned work. |

## Credits

Cemu PS5 builds on the work of the following projects and contributors:

- **[Cemu](https://github.com/cemu-project/Cemu)** — the emulator, by the Cemu team and contributors.
- **[Cemu community graphic packs](https://github.com/cemu-project/cemu_graphic_packs)** and **[chriztr's shader caches](https://chriztr.github.io/cemu_shader_and_pipeline_caches/)** — downloaded by the application; not included in this repository.
- **PS5_PayloadSDK, PS5_Vulkan, PS5_Mesa and PS5_VulkanTemplate** by Mihawk, together with **Mesa RADV** — the PS5 development foundation and Vulkan driver.
- **Crux2** and **OGBox** by Press5elect — network shares, data-folder handling, the write helper and the In-Game Menu layout.
- **ps5-native-app-boilerplate** by BlackBearReloaded — start-up code and sandbox helper.
- **[Porpoise](https://github.com/elripalda/Porpoise-Dolphin-Emulator-for-PS5)** by Ruben — server and network-share discovery.
- **[Cemu Extend](https://github.com/CemuExtend/CemuExtend)** — execution support for `.cemod` packages.
- **PS5 Button Icons and Controls** by Zacksly, licensed under CC BY 3.0 — controller button artwork.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)**, licensed under MIT — FSR1.
- **Cemu PS5 logo and banner** by Press5elect.

Detailed authorship and licensing information for included components is available in [`ps5/notices`](ps5/notices) and `licenses/README.txt` in the title folder.

## License and trademarks

Cemu is licensed under the [Mozilla Public License 2.0](LICENSE.txt). The files in this port that are derived from or changed from Cemu remain under that license.

The port's original files are licensed under GPL-3.0-or-later with an additional attribution term under section 7(b). Source code and legal notices for derivative works must retain **"Cemu-PS5 by Press5elect"**, regardless of how the derivative work is produced, including with AI tools. Files originating from Crux2 and OGBox retain their respective attributions. See [`NOTICE`](ps5/notices/NOTICE) for the complete terms.

"Wii U" is a trademark of Nintendo. "PlayStation", "PS5" and "DualSense" are trademarks of Sony Interactive Entertainment. Cemu PS5 is an independent project and is not affiliated with Nintendo, Sony Interactive Entertainment or the Cemu team.
