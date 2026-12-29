# Save states: what stands in the way, and the plan

2026-12-27, read in Cemu's code, in this port and in RPCS3's savestates. All four stages are built and pass on the PC (2026-12-29). States were made and loaded on a console with build f47905c5; what came after it has not run there.

## Size is not the obstacle

A Wii U game has 1 GiB of main memory, 32 MiB of fast memory and some system areas (`MMU.cpp`), about 1.3 GiB at most.
Empty pages are left out and the rest is compressed, on spare processor time. The real size has to be measured per game.

## What is

1. **Threads that wait inside Cemu.** Each Wii U thread has a native stack of its own (`OSHostThread`, a fiber). A thread that waits
   in a system function has part of its state only there, and a native stack means nothing to the next start of the title.
   - Waiting goes through few places: `queueAndWait` has 16 callers and `PPCCore_switchToSchedulerWithLock` about 10 more, nearly all in coreinit.
   - Harder: native code that calls the game's code and waits for it (`PPCCoreCallback`, 112 calls), and the system services' own threads.
2. **State in ordinary C++ variables:** open files and their positions (`iosu_fsa.cpp`), system services, sound voices and the mixer,
   alarms, the graphics registers (`LatteGPUState`), loaded modules, the numbers of the library functions (given out in the order they are first used).
3. **Pictures that exist only on the GPU.** What a game draws stays there and is not written to its memory. What it draws
   every picture comes back by itself; what it drew once (a map, a shadow, a menu's background) would be missing or black.

## What RPCS3 does

- A waiting system call is not saved. The thread is marked (`cpu_flag::again`), goes back to before the call, and makes it again after loading.
- It stops the machine, saves, and starts again from the state: saving and loading are the same path as a normal start.
- It refuses while something cannot be saved (a video decoder, a game's save being written) and says why.
- Every part has its own version number, so an old state is refused instead of loaded wrongly.
- Memory only the GPU has is written back to the game's memory first.

## What my other emulators do (read 2026-12-29)

| | What a state is | Loading | A thread that waits in the system |
|---|---|---|---|
| PSFlyCast | The whole Dreamcast, every chip in a fixed order | Into the running game, stopped | Does not arise: the console's own code runs, the chips are data |
| Crux2 | The whole PS2 (PCSX2's format), the GS's memory too | Into the running game, at a safe point | Does not arise, for the same reason |
| OGBox | Memory, and the replaced kernel as sections: threads, timers, open files, devices | OGBox starts again with the state | The state is taken as a thread enters the kernel, nothing of the call done: after loading, the call runs again. Threads that wait are data in the kernel's lists |
| RPCS3 | Memory, and every part of the replaced system | The machine starts again from the state | Marked, put back before its call, and it calls again |

Cemu replaces the system as OGBox and RPCS3 do, so those two are the model. It is harder than OGBox: there a waiting thread is only data,
in Cemu each one also has a native stack. PSFlyCast and Crux2 give the handling of files and slots.

Taken into the plan:

- **Loading starts the title again with the state** (OGBox, RPCS3): the normal start builds everything, then the state replaces it.
- **The GPU first:** stop it at the end of a picture, let its work finish, write its results back, then stop the threads (OGBox).
- **Sections** with a tag, a version, a length and a checksum each; fields written by name and type, never a struct copied whole. OGBox's
  build stops when a saved struct changes and its version does not.
- **Memory in 64 KiB blocks:** empty ones left out, the rest compressed on several threads. OGBox: 128 MiB became 23 MiB, saved in 0.8 s.
- **Written to a second file, then renamed;** an old state stays whole when a save fails (OGBox, RPCS3). Leaving waits for the write (Crux2, OGBox).
- **Not while the game writes its own save:** wait until about 2 s after its last write, not until it closes the file; OGBox's first rule
  refused every state in a game that keeps its save open.
- **Nothing that belongs to the console goes in:** a state in OGBox once brought back an old accounts area and an account was lost. Accounts,
  Miis, settings and saves stay out.
- **Undo the last load** (Crux2), **the same state is not written twice** (PSFlyCast), **a limit on number and size** (RPCS3: 4 files, 4 GiB).
- **An old format** is converted where the change is known (Crux2), else refused with the reason.

## The plan

| Stage | Work | Done when |
|---|---|---|
| 1 (done on the PC) | Threads: stop them between two time slices; a thread that waits in a call says how the call is finished without its native stack. Memory, clocks, alarms, modules, function numbers. | A test program with threads, mutexes, events, message queues and alarms is saved on the PC, loaded by a new process, and gives the same results as without the state, in both CPU modes |
| 2 (done on the PC) | Files, sound, controllers, the GPU's registers and queue; a refusal with its reason for the rest | The graphics and sound test programs go on after loading |
| 3 (done on the PC) | The GPU's own pictures, at the resolution they were drawn in | A picture drawn once before the state is still there after loading, bit for bit |
| 4 (done on the PC; the console's part not run) | Slots with a picture and a time in the In-Game Menu, in the Wii U Menu look; size and time on the console; checksums; space checked first | On the console, several games are saved and loaded, also after a restart of the app |

## Stage 1 as built

- **A stop where nothing is half done** (`coreinit_Thread.cpp`). With the pause set, a core always goes to its idle loop and waits there. Every thread is then in the game's own lists. The In-Game Menu's pause uses the same.
- **Wait records** (`coreinit_WaitRecord.h`). Each call that can wait says how it is finished without its native stack: made again (a mutex, a semaphore, a
  message), returned from (an event), or finished in steps (a condition's mutex taken again, a sleep's alarm set again). The check at each save: the instruction the thread stands at must be the call the record is for.
- **No record, no state.** A thread inside other native code gets a millisecond more, again and again for up to 5 s; then the save is refused with the function's name.
- **The file** (`src/Cafe/SaveState`): six parts (what it fits, the loaded libraries, Cemu's own variables, memory, the libraries' variables, threads), each with a length and a checksum. All of it is checked before anything of the game is touched. Memory in blocks of 64 KiB, empty ones left out. Written beside the old one, then renamed.
- **Refused, with the reason:** another game, update, build, CPU mode or memory size; a `.cemod` mod.
- **Test:** `ps5/tests/guest/run-state-test.py` (the suite's `save states`).

## Stage 2 as built

- **Files:** each open file with its place and position, folders with the listing the game got, the save folder. Loading opens all of them first; a file that is gone or has another size refuses the state before the running game is touched.
- **The system's libraries and services:** each says its own C++ variables, and the same function writes and reads them (`PS5StateStream`). A library the game loaded later is loaded or released to match, at the place it had.
- **Sound:** the voices, the mixer and what is queued. **Controllers:** what a library remembers of them; the player's own controller settings are not part of a state.
- **The GPU:** it stops between two pictures with its work finished and read back, then its registers, its queue and its counters are saved. Textures and shaders are made again from the game's memory.
- **Refused at once, with the reason:** a video being played, network connections, the camera, a figure portal, a game that maps memory itself, a `.cemod` mod. The game that is running must pass this too when a state is loaded.
- **Refused if it lasts longer than 5 s:** a request to the system without an answer, a texture the game holds open, packing (zlib), a figure or tag on the GamePad.
- **Refused when loading:** the state's game had loaded modules of its own (not the system's) that are not loaded now.
- **Not tested yet:** loading in a second game of one run.
- **Tests:** `run-state-test.py` as before, now with files, sound, settings, services and libraries loaded and released; `run-state-picture-test.py`: six scenes of the graphics program, each saved, gone back to and
  loaded by a new process, must show the same picture 60 to the byte.

## Stage 3 as built

- **What is saved** (`LatteSaveState.cpp`, the state's seventh part): every texture the GPU has written, with all its levels and slices, depth and stencil too, at the size it was drawn in; and what Cemu knows of it (which of two
  textures in the same memory is newer, whether the memory was looked at). Every other texture is made again from the game's memory when it is used.
- **Bit for bit:** the texels are copied in the image's own format, never converted (`TextureStateVk.cpp`), in pieces of 4 MiB through a buffer of 64 MiB, each piece compressed on its own.
- **Loading** makes the textures again in the order they were first made, after the old ones' memory is free. The last picture of each screen is among them, for the In-Game Menu.
- **Community patches** that change the game's code or the size of its pictures must be the same, with the same presets, as when the state was made. Else it is refused before the running game is touched. Patches that only change shaders do not count.
- **Not measured:** the time and the memory it takes on the console. At 4K a game can have more than 1 GiB of such textures, and the compressed copy is in memory until the file is written. Stage 4 has to answer that.
- **Test:** `run-state-picture-test.py`, now with textures that are drawn in the first picture alone, in several formats, and with a community patch that doubles the resolution. A state made again right after loading must
  have the same textures in it, bit for bit. With the copy back left out, the test fails.

## Stage 4 as built

- **Where:** the In-Game Menu's Save States tile: six slots for each game, each with a picture of the game, the date and time, and the size. `frontend/StateSlots.cpp` makes, loads and deletes them on a thread of its own while the
  menu stays; `ui/InGameMenu.cpp` asks again before a slot is replaced, loaded or deleted. The files are `saveStates/<title ID>/slot<N>.state` in Cemu's user data.
- **The file** begins with what the list shows, so listing six states reads a few hundred kilobytes, not the states. A state from another version of Cemu PS5 is shown, and can be deleted but not loaded.
- **Writing:** the free space is looked at first (the old state stays until the new one is complete, so there must be room for both). The file goes through the write helper, because a state is a large part of what the console lets a title
  write at full speed; it is written beside the old one, its size is checked, and then it takes the old one's place.
- **Measured on the PC** with a game I own, on the software renderer at 1280x720: 64 MB in its first dialog, 322 to 360 MB in its menus and scenes. The game stands still for 0.2 to 1.0 s, writing takes up to 0.7 s, loading 0.2 to 1.1 s. Each
  step into the game began with a load in a new process, and it went on with the right picture and answered the controller each time.
- **Not measured:** the console. The boot log's `Save state:`, `states:` and `memory` lines give it (TESTING 5.76).
- **Test:** `run-state-slots-test.py` (host tests, "state slots"), the preview's `ingame-menu-states*` pictures, and `cemu-guest-host --play --script`, which plays a title from a list of presses, pictures, saves and loads.

## Smaller, with their patches, and started from Home

- **Why sharing.** About 60% of a state of the game I measured is data the game keeps compressed itself, so a stronger compression saves little: level 9 instead of 1 saved 6%. But states of one game have most of their memory in common.
- **Shared files** (`StateMemory.cpp`). Memory is cut where its content says so (a rolling checksum, parts of 4 to 64 KiB), so data that has moved is still found. Each part is known by its SHA-1 and stored once, in `shared<N>.pack` beside the
  states. A state names the files it needs. A file no state names is deleted, but nothing is while one of the states cannot be read. A file that only a replaced state needed is used again only while at least half of it is.
- **Written in this order:** the shared file, then the state, each under another name first. A stop in between leaves the older states whole.
- **The GPU's pictures** are stored as differences to the texels to the left and above, byte by byte, then compressed (zstd 3). In three scenes that took 34 to 40% off, and it is still bit for bit.
- **Measured on the PC**, the same game at 1280x720: the first state 292.5 MiB (before: 325), the second 7.1, the third, in another scene, 42.8: together 343 MiB (before: about 1006). Loading takes about 1.1 s in a new process.
- **Community patches.** A state has the names and presets of the patches it was made with. With others on, the game starts again with the state's (`GraphicPack2::ps5UseChoices`), for that run alone: what the player changes meanwhile goes into
  the player's own choice, which is what `settings.xml` has. A patch that is gone, or has lost the preset, refuses the state by name.
- **Starting from a state** (`frontend/StateSlots.cpp`, `StateStart`). The title is prepared as always and held before its first step, the state is loaded, and it goes on.
- **Not measured:** the console, and a game at 4K.
- **Test:** `run-state-slots-test.py`.

## Limits that stay

- A state belongs to a game, its update, its mods, and the build of Cemu PS5 that made it. Another combination is refused. With other community patches the game starts again with the state's.
- Game saves are not part of a state and are not turned back by one.
- States are written only when the player asks: a big file costs the internal drive writes, and the console slows writes after about 1.3 GiB.
- Online play, amiibo, video playback and the software keyboard are refused at first.
- Nothing of it runs while a game plays, so it costs no speed.
