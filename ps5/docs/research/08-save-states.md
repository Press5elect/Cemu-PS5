# Save states: what stands in the way, and the plan

2026-12-27. Read in Cemu's code, in this port and in RPCS3's savestates. Nothing is built yet.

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
| 1 | Threads: let the ones that can run reach a place in the game's own code, and put the waiting ones back before their call. Memory, clocks, alarms, modules, function numbers. | A test program with threads, mutexes, events, message queues and alarms is saved on the PC, loaded by a new process, and gives the same results as without the state, in both CPU modes |
| 2 | Files, sound, controllers, the GPU's registers and queue; a refusal with its reason for the rest | The graphics and sound test programs go on after loading |
| 3 | The GPU's own pictures, at the resolution they were drawn in | A picture drawn once before the state is still there after loading, bit for bit |
| 4 | Slots with a picture and a time in the In-Game Menu, in the Wii U Menu look; size and time on the console; checksums; space checked first | On the console, several games are saved and loaded, also after a restart of the app |

- A state belongs to a game, its update, its mods and community patches, and the format's version. Another combination is refused.
- Game saves are not part of a state and are not turned back by one.
- States are written only when the player asks: a big file costs the internal drive writes, and the console slows writes after about 1.3 GiB.
- Online play, amiibo, video playback and the software keyboard are refused at first.
- Nothing of it runs while a game plays, so it costs no speed.
