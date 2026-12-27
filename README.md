# Cemu PS5

<img width="1728" height="576" alt="Cemu PS5" src="https://github.com/user-attachments/assets/26795395-49be-432e-a68c-b02faa5dd9b6" />

**The Wii U, on your PS5.** Cemu PS5 is an unofficial port of [Cemu](https://github.com/cemu-project/Cemu),
the Wii U emulator, made into a native homebrew title (`PPSA99250`) for jailbroken PlayStation 5
consoles. It's made by Press5elect.

![The menu, with made-up test titles](ps5/docs/frontend/wiiu-home.png)

**Downloads** are on the [Releases](https://github.com/Press5elect/Cemu-PS5/releases) page: one ZIP and
its `SHA256SUMS`.

> **It's free, and it lives here only.** Cemu PS5 costs nothing and is only published on this GitHub
> page. If someone asks you to pay for it, or offers it from somewhere else, that isn't this project.
>
> **No piracy, ever.** There are no games, keys, system files or firmware in this repository or in any
> release, and there never will be. Play backups of games you own, made yourself.
>
> **Please report problems here, not to Cemu.** The Cemu team doesn't make or support this port.

## What to expect

This is **experimental** software. Some games play well. Others slow down, show wrong graphics, lose
sound, or stop. Demanding games can drop below full speed at 4K, and the first minutes of a game can
stutter while its shaders are built.

How it works: the Wii U's PowerPC code is translated to the PS5's processor by Cemu's own recompiler,
on several cores. The graphics go through Cemu's Vulkan renderer and RADV, Mesa's Vulkan driver, which
is part of the title.

Not everything below has been tried on a console yet:

| | |
| --- | --- |
| **Used on a PS5** | Games from a network share, community patches, rendering at 4K, downloaded shader caches, 120 Hz output, start-up sounds, the GamePad's screen on a phone with touch, motion aiming, Return to Library |
| **Tested on a PC only, or not confirmed yet** | Real Wii Remotes, the microphone, Remap Buttons and inverted sticks, Game Update, mods and `.cemod` packages, VRR |
| **Not there** | Online play, save states (Cemu has none) |

## Getting started

1. **Install it.** Copy the `PPSA99250` folder from the ZIP to `/data/homebrew/` on the console. To
   update, replace that folder: your games, saves and settings are not in it.
2. **Start it** with your homebrew launcher. The first time, it asks where to keep its data (the console's
   storage, a USB drive, extended or M.2 storage, or a folder you choose) and lets you set up your account:
   the name, Mii, birthday and country that games see (all optional). **Settings > Folders > Data Folder** moves
   the data later.
3. **Bring your games.** Put them in `/data/cemu/games/`, or choose any folder in **Settings > Folders >
   Game Paths**:
   - on the console, extended or M.2 storage;
   - on a USB drive. Folders named `wiiu`, `wii u`, `games`, `cemu` or `cemu-ps5` at its top are looked
     through by themselves;
   - on a computer or NAS. **Settings > Folders > Network Shares** finds SMB and NFS servers for you.

   USB drives, extended and M.2 storage need the payload loader (elfldr, port 9021) running when Cemu PS5
   starts. Without it everything else works.
4. **Start a game** with CROSS. Before it begins, its shader cache is downloaded when there is one, and
   shaders are built. The first start takes longest.

### Formats

| Format | Needs keys |
| --- | --- |
| Extracted game: a folder with `code`, `content` and `meta` | no |
| `.wua` | no |
| Installable package: `title.tmd`, `title.tik` and `.app` files | no |
| Homebrew: `.wuhb` | no |
| Disc image: `.wud`, `.wux`, `.iso` | yes: your disc's key in `keys.txt`, or in a `.key` file beside the image |

`keys.txt` and the optional files (the Wii U's shared fonts, the Mii files, `otp.bin`, `seeprom.bin`) are
copied in with **Settings > Folders > System Files**, from any folder. Most games need none of them:
replacements are built in for the fonts, and games that check for the Mii files start without them.

### Around the menu

- **CROSS** starts a game, **SQUARE** opens its options, **TRIANGLE** shows its details, **CIRCLE** goes back.
- **DOWN** from the last row goes to the dock: Library, account, Community Patches, Controllers, Folders,
  Settings and About.
- **OPTIONS** opens a short menu: controllers, Phone GamePad, add or refresh games, color, close.

### In a game

**OPTIONS** opens the **In-Game Menu**, and the game pauses.

![The In-Game Menu](ps5/docs/frontend/ingame-menu.png)

It switches the TV between the TV's and the GamePad's screen, shows the code for your phone, changes
community patches, and goes back to the library. **More** has this game's settings, the screen layout, the
overlay, the volume, the controllers, the boot log and Restart Game. TRIANGLE chooses what More shows.

## The controller

Your DualSense is a Wii U GamePad, for player 1. Other connected DualSenses are Pro Controllers. A is
CIRCLE, B is CROSS, X is TRIANGLE and Y is SQUARE, where they are on the Wii U. Click the right half of the
touch pad for + and the left half for −. The touch pad is also the GamePad's touch screen, the DualSense's
motion is the GamePad's, and its microphone is the GamePad's when a game listens.

If you'd rather have OPTIONS as +, **Settings > Controls > In-Game Menu Button** puts the menu on holding it.

**Controllers**, in the dock, changes what each of up to four players holds: a GamePad, a Pro Controller, a
Classic Controller or a Wii Remote (pointed at the TV, sideways, or with a Nunchuk).

- **A DualSense as a Wii Remote:** turn it to point, shake it to shake.
- **TRIANGLE** opens **Remap Buttons**: every button on one page, and each stick can be inverted.
- **OPTIONS** has profiles, a second controller for the same player, rumble and motion.
- **SQUARE** pairs a **real Wii Remote** (experimental). It needs a USB Bluetooth adapter that works without
  a firmware file, such as one with a CSR8510 chip, and for the pointer a sensor bar with its own power. The
  console's own Bluetooth can be used instead; that is off, and the page explains the risk before you turn it on.

A game can have its own controllers: **Game Settings > Own Controllers**.

### The GamePad's screen on your phone

Choose **Phone GamePad** in the In-Game Menu and scan the code with your phone's camera. The phone shows the
GamePad's screen and its touch screen is the GamePad's, while the TV keeps the TV's picture and you play on
the DualSense. No app is needed. The phone has to be in the same network. It works over plain HTTP, so use
it in a network you trust.

## Settings

**The defaults are the most accurate settings, not the prettiest.** What changes the picture is off until
you turn it on. Where a setting is Cemu's, it has Cemu's name, and the text beside the list explains it.

- **General:** the color of the menus (White, Dark, Blue, Green, Orange, Red, Pink or Purple), the clock,
  motion, and the CPU mode.
- **Graphics:** the output (up to 2160p, 60 or 120 Hz, VRR), both screens on the TV side by side, one above
  the other or picture in picture, the upscale filter with FSR1, and how shaders are built.
- **Audio:** the TV's sound, the GamePad's sound (it can play on the DualSense's speaker), the microphone and
  the games' start-up sounds.
- **Controls:** the controllers, Phone GamePad and the In-Game Menu's button.
- **Folders:** games, data, shares, USB drives and system files.
- **Debug:** the boot log and tools for finding faults. Leave these alone unless I ask for them.

**Game Settings** (SQUARE on a game, or More in the In-Game Menu) gives one game its own values. Everything
else follows Settings.

## More to explore

**Community Patches.** Cemu's community graphic packs: higher resolutions, 60 FPS, fixes and enhancements. They
are downloaded at the first start and kept up to date, and each game lists its own. Those Cemu turns on by
default are on; the others are your choice. **To play at 4K, turn on a game's resolution pack:** Display
Resolution alone only scales the picture.

**Shader caches.** Before a game starts, its cache is looked up in
[chriztr's collection](https://chriztr.github.io/cemu_shader_and_pipeline_caches/) and downloaded if it is new.
What your console built itself is kept. SQUARE on a game > **Shader Caches** shows or removes them.

**Mods.** SQUARE on a game > **Mods** > **Add Mod...** takes a folder or a ZIP file with the game's replaced files,
and Cemu Extend's `.cemod` packages. The game's own files are never changed. A `.cemod` is a program: it stays
off until you have read what it asks for and allowed it.

**Game Update.** SQUARE on a game > **Game Update** downloads the newest update from Nintendo's servers, checks it
and installs it. Games and DLC can't be downloaded.

**Where your data lives.** Settings and controllers are in `/data/cemu/config`. Saves and installed titles
(`mlc01`), caches, patches and mods are in the data folder, `/data/cemu` unless you chose another.

## Reporting a problem

First try the game with its community patches and mods turned off and default settings. Then open an
[issue](https://github.com/Press5elect/Cemu-PS5/issues) with:

1. what happened and how to make it happen again;
2. the game's **title ID**, shown in the In-Game Menu, and its version;
3. your Cemu PS5 version (About), your PS5's firmware and your launcher;
4. `cemu-boot.log` from the title folder, `/data/homebrew/PPSA99250/`. After a crash it is there by itself. If
   nothing crashed, choose **More > Save Boot Log** in the In-Game Menu first. Copy it **before you start Cemu
   PS5 again**; the run before is kept as `cemu-boot.previous.log`.

For wrong graphics, a photo or a screenshot helps most. The log can name your folders and network shares, so
look through it before you post it. Never attach or link games, keys or system files.

## Building it yourself

You need Linux, clang and LLD, CMake, Ninja and Python 3 with Pillow, and next to this repository my PS5 stack:

- [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK): the toolchain and the platform layer;
- [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan): the link recipe and the packaging tool;
- [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa): the driver.

```bash
git submodule update --init dependencies/imgui dependencies/ZArchive dependencies/Vulkan-Headers
ps5/tools/bootstrap.sh              # what is missing on this machine; changes nothing
ps5/tools/build-radv.sh release     # the driver, with my patches from ps5/patches
ps5/tools/build.sh                  # the title: dist/PPSA99250/
ps5/tests/run-host-tests.sh         # the tests that need no console
```

`ps5/deps.lock` pins every revision. The port's own code is in `src/platform/ps5` and `ps5`; each change to
Cemu's files is marked `PS5:`. To build Cemu for Windows, Linux or macOS, use
[Cemu's repository](https://github.com/cemu-project/Cemu).

| Document | What is in it |
| --- | --- |
| [History](ps5/docs/HISTORY.md) | every change, with how it was tested |
| [Testing](ps5/docs/TESTING.md) | the tests, and the steps for the console |
| [Frontend](ps5/docs/FRONTEND.md) | every page and setting in detail |
| [Architecture](ps5/docs/ARCHITECTURE.md) | how the port is built |
| [Roadmap](ps5/docs/ROADMAP.md) | what is done and what is next |

## Credits

- **[Cemu](https://github.com/cemu-project/Cemu)** by the Cemu team and its contributors: the emulator.
- **[Cemu's community graphic packs](https://github.com/cemu-project/cemu_graphic_packs)** and
  **[chriztr's shader caches](https://chriztr.github.io/cemu_shader_and_pipeline_caches/)**: downloaded, not
  included.
- **PS5_PayloadSDK, PS5_Vulkan, PS5_Mesa and PS5_VulkanTemplate** by Mihawk, and **Mesa's RADV**: the foundation
  and the driver.
- **Crux2** and **OGBox** by Press5elect: the network shares, the data folder, the write helper and the In-Game
  Menu's layout.
- **ps5-native-app-boilerplate** by BlackBearReloaded: the start-up code and the sandbox helper.
- **[Porpoise](https://github.com/elripalda/Porpoise-Dolphin-Emulator-for-PS5)** by Ruben: finding servers and shares.
- **[Cemu Extend](https://github.com/CemuExtend/CemuExtend)**: the code that runs `.cemod` packages.
- **PS5 Button Icons and Controls** by Zacksly (CC BY 3.0): the button pictures.
- **AMD FidelityFX Super Resolution 1** (MIT): FSR1.
- The Cemu PS5 logo and banner by Press5elect.

Every part, its authors and its license are in [`ps5/notices`](ps5/notices), and in `licenses/README.txt` in the
title folder.

## License

Cemu is licensed under the [Mozilla Public License 2.0](LICENSE.txt), and so are its files that I changed. The
port's own files are GPL-3.0-or-later with an attribution term under section 7(b): keep **"Cemu-PS5 by
Press5elect"** in the source and legal notices of anything based on them, however it is made, with AI tools
included. The files that came from Crux2 and OGBox keep their attributions too. [`NOTICE`](ps5/notices/NOTICE)
has the terms in full.

"Wii U" is a trademark of Nintendo; "PlayStation", "PS5" and "DualSense" are trademarks of Sony Interactive
Entertainment. This project is not affiliated with either, or with the Cemu team.
