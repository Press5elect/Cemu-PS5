# Cemu-PS5: testing strategy

Date: 2026-12-21. Nothing has been run on a console. §9 gives each capability's status; none is Runtime or
Hardware verified.

## 1. Classification scheme

A capability is reported only at the highest level its evidence proves. Each step requires the previous one.

| Level | Meaning | Evidence required |
|---|---|---|
| **Not implemented** | No code | — |
| **Implemented** | Code exists in the tree | Commit |
| **Build verified** | It compiles and links for the PS5 (and the PC builds still pass) | Build log, build identity |
| **Runtime verified** | It ran correctly in a host test or in the PC build of the same code path (`pc-ps5abi`, mock platform) | Test output |
| **Hardware verified** | It ran correctly on a PS5 | Boot log + run record (command, build identity, result), kept per run |
| **Experimental** | Opt-in, off by default, not yet proven to help or to be safe | Setting row marked Experimental |

**Rules:**

- Evidence is the command, what it returned and what it proves (`ps5-console` skill, "Rules of evidence").
- Failures are recorded at the same detail as successes.
- No benchmark number is written without its method and run-to-run spread.
- Third-party figures are quoted as claims.
- Committed docs name no games: test titles are codes T1–T10. Their mapping lives in an ignored local file
  (`ps5/tests/titles.local.txt`).

## 2. Host (PC) tests

All run from `ps5/tests/run-host-tests.sh [WORK]` on Linux x86-64, under ASan/UBSan, plus TSan where threads
are involved (the mapper and fiber tests under UBSan only: ASan's shadow memory covers 64 GiB, where the
console's ranges start, and ASan does not follow a switch of stacks). Only the platform layer's headers come
from the payload SDK (`ps5platform/`); the C and C++ libraries are the PC's. CI is not set up yet. Status
2026-12-21: the clock, mapper, fiber, thunk, guest report, write policy, settings, init-drift, title, audio, input, pause and input profile tests exist and pass, with the
cases bug hunt round 1 added (HISTORY.md); the rows below without a file are still proposals.

| Test | Covers |
|---|---|
| Upstream PC build (`pc-release`) builds and starts | the guards break nothing |
| Guest test program on PC Cemu (§2.1; not in `run-host-tests.sh`: it needs devkitPPC and a PC build of Cemu's core) | the interpreter's results, the recompiler's against them, and the PS5's thunks and prologue in Cemu's real recompiler (`pc-ps5abi`). T1 on `pc-ps5abi` is the owner's (no game data here) |
| Thunk test (`thunk_test.cpp`) | MS-x64 callee-saved registers (RBX, RBP, RDI, RSI, R12–R15, XMM6–15) preserved; args RCX/RDX/R8 → RDI/RSI/RDX; RSP 16-byte aligned at call; one thunk per target, chunks filled and a new one made |
| Renderer limits (`copy_limits_test.cpp`, `descriptor_pools_test.cpp`, `stored_shader_test.cpp`) | No copy or readback leaves its image or buffer (against a count of the texels); a full descriptor pool is followed by another, freed room is used first, every set goes back to its own pool; a stored fetch shader that Cemu's parser would stop the emulator on is left out |
| Guest report (`guest_report_test.cpp`) | the console's reader of the test program's lines (`frontend/GuestTestReport`): a Cemu log prefix in front, the lines kept for comparing, failed checks and timers, a missing end line, clock drift from the marks against the 0.1 % limit |
| Fiber test (`fiber_test.cpp`) | a new fiber starts with the guest cores' MXCSR (FTZ, no DAZ; DAZ too with the Debug setting), not its creator's; 10⁶ switches between a thread and a fiber, MXCSR and the x87 control word checked on both sides after each; RBX, RBP, R12–R15 kept across a switch to a fiber that changes them; the entry's stack 16-byte aligned; the unit below a stack has no access; 8 threads with fibers at once; 40,000 guest threads made and ended, 40 at a time (the stacks pooled: at most 8 left) |
| Mapper test on `mock_platform.cpp` (`mapper_test.cpp`) | placement (both GPU windows, below 64 GiB, 1 TiB; a range the layer puts in a window is given back and placed again); MEM1/MEM2 committed, zero, decommitted, zero again; a decommit covering part of a 64 KiB unit leaves the unit's other pages as they were (the layer's re-protect corrected); the jump table in blocks; executable memory runs; the counts. Bug hunt 1, on a mock that places ranges as the layer does (a taken hint refused, then the view area from 16 GiB): 40,000 fiber stacks reserved and given back, and the jump table at 100 boots, in the same place each time; the heap's 16 GiB at `PS5_HEAP_HINT` held, and 300 stacks placed past it; a space held right after guest memory, and the next range placed after it (never retried below 64 GiB); a commit the layer fails part of the way rolled back; a decommit it fails part of the way leaving the table true. Bug hunt 2, on both mock models (a taken hint placed elsewhere, as the layer does, and moved up, as the kernel does, PROBE.md): 64 MiB held right after guest memory, then four fiber stacks placed past it. Bug hunt 3: a range the layer places 4 GiB above the hint does not mark the space between as held (the next range goes below that place); a move up by more than a range doubles the skip instead |
| Clock test (`clock_test.cpp`, Crux2's) | TSC→ns conversion, slew bounds, jump handling, drift over simulated hours at ±300 and ±2000 ppm, a console at rest, other clocks, a rate not believable, 8 threads (TSan), the rate handed to PPCTimer and HighResolutionTimer |
| Write policy (`write_policy_test.cpp`) | which writer a path is (boot log, settings, title list cache, caches, mlc01, keys.txt; `settings.xml_<n>.tmp` and `title_list_cache.xml__tmp` as their files); bytes to a regular file counted under the writer it was opened for; pipes and standard error not counted. Bug hunt 2: whether a descriptor is a regular file found once (a descriptor not seen opening included) and forgotten at close; a number reused by a pipe not counted |
| Write wraps (`write_wraps_test.cpp`, linked with the title's `--wrap` list) | Bug hunt 3: a descriptor number used again never carries its last file's writer: a FILE closed by `fclose` (unseen, as in the title) whose number is taken by an unwrapped `openat` or `socketpair` and written bare, or by `fdopen`; a read-only open; `accept`; `dup`, `dup2` and `fcntl(F_DUPFD)` count as the original's file |
| Save file (`save_file_test.cpp`) | Bug hunt 3: XMLConfig's save on the console (`storage/SaveFile.cpp`): a save to a full disk (`/dev/full`: `fflush` fails), with the stream's error flag set, or that its writer failed removes the temporary file and leaves `settings.xml` and its `.bak` as they were; a save that works keeps the replaced file as `.bak`; a failed rename is a failed save |
| Audio stream (`audio_test.cpp`, the `audio` section) | M7 (§2.4): Cemu's blocks to AudioOut's grains on a simulated clock: 30 minutes with no underrun and the queue never more than a grain past Cemu's latency (inside one 60 Hz frame), with the audio clock 100 ppm slower and faster than the guest's; the pause (silence, nothing taken, nothing counted, the resume on the same sample); an underrun and the start again at the latency; stereo, 5.1 to stereo at -3 dB, a one-channel port, the volume |
| Pad maths (`input_test.cpp`, the `input` section) | M7 (§2.4): the sticks and triggers as Cemu's SDL controller gives them; the buttons of a sample; a touch pad click is a button, not a touch; the GamePad touch point within 2% of the finger's place over the whole pad (worst 0.03%); the motion units and axes as SDL's (rad/s, m/s² → g); the players' light bar colours |
| Input profile (`cemu-guest-host --input-test`, the `input profile` section; `pc-core`) | M7 (§2.4): the PS5 pad controller in Cemu's own InputManager with a stand-in pad: the default VPAD on player 1, Cemu's default mapping, `controller0.xml` saved and read back the same, a press, a stick, a touch and the motion through Cemu's VPAD controller |
| GamePad layout maths (`screen_layout_test.cpp`) | every layout, corner and size at 1080p/1440p/2160p with either screen as the main one: inside the picture, in its shape, every pixel belongs to one of them (M8) |
| Settings inventory | every row has a default, a class (Accurate/Trade/Enhancement/Test) and help text; trade/enhancement defaults equal the accurate value; no env/file switch without a row; a choice name changed at an index (saved values would flip) fails until the baseline is blessed |
| Init-drift check (`ps5/tools/check-init-drift.py`) | every call of upstream `CemuCommonInit` and `CemuApp::OnInit` is a marked step of `Init.cpp` in the same order, or in its allowlist with the reason (`FileLoad` comes with game start) |
| Notices (`stage-notices.py --check`) | every file in `dist/` is on the package's exact list (or a licence text a part names), so no keys, `otp.bin`, `*.wud`, logs or a leftover `test-run.txt`; every executable is covered by `components.json`; the logo's sha256 is the owner's; `build-identity.txt` names this tree's revision with no uncommitted changes; a placeholder `icon0.png` is a warning |
| Title test (`titles/run-title-test.py`; needs devkitPPC and the `pc-core` build, which the script builds; skipped without devkitPPC) | M5 (§2.2): the test titles in every format listed, mounted and run to their exit through Debug › Title Mount Test on the PC's driver, base, update, DLC and save checked; a second run rewrites none of the files Cemu keeps (`title_list_cache.xml`, `account.dat`, `persisid.dat`, the saves' `meta.xml` and `iconTex.tga`), and a third none of these or `PlayStats.dat` and `PlayDiary.dat` (the second run makes them; bug hunt 4: before, they were never compared); an unreadable keys.txt and a damaged `account.dat` left as they are; `make-test-titles.py` refusing a folder it did not make |
| Frontend preview (`ps5/tests/ui-preview/run-preview.sh`) | the launcher drawn by a software rasteriser to PNGs; settings write count (bug hunt 3: none while in a category, one on leaving a category with a change, none on leaving Settings after it, none for a visit whose changes were undone); texture lifetime; steady-state allocations and frame cost. Bug hunt 2: the font atlas is made outside both contexts and updated before each frame, as on the console, with ImGui's assertions on; the bench fails unless the atlas keeps one texture. Settings › Folders draws every page, the folder/file browser, the on-screen keyboard and the system-files page with a fake service (`FakeFolderServices.h`). Bug hunt 4: a folder on a share is listed as a job ("Reading the folder..."); a share is refused as the MLC; the NFS form's last row (Save Changes) saves the share with its uid and gid; the default share account's password is saved; Restore asks first and deletes the copy on the second press; it fails the run if any of these fails. M7: Settings › Audio and Controls, Cemu's Input settings (the players, a player's page, a mapping being captured, saved), the In-Game Menu paused and with the GamePad's screen, the Wii U software keyboard over a game, the Hold Options short press as the + button |
| Folders (`folders/folders_test.cpp`, the `folders` section; address and undefined-behaviour sanitizers) | Bug hunt 4: a system file copied in (`SystemFileCopy.cpp`): an empty file or source refused with the target as it was, put in place whole with no `.new` left, the same bytes not written again (same inode and mtime), a folder made; from a share on the memory backend: copied, and a file missing there, an empty one or a share not mounted refused with the target as it was; the list of files copied in (written only when it changes, removed when empty); keys.txt's keys counted without Cemu's example key (`KeysText.h`); the background jobs (`FolderJobs.h`): a result polled once, a job cancelled while its work blocks and the runner destroyed with a job still blocking (the work finishes on its own; a use after free fails), 64 short jobs cancelled, polled or left to the destructor |
| Elevation (`elevation/elevation_retry_test.cpp`, Crux2's) | the elevation client: the payload loader asked again for a few seconds, the helper's answer final, the boot-log steps; `ok_unbalanced` passed through as elevated (the title logs it as a warning) |
| Virtual file layer (`ps5/tests/run-host-tests.sh`, the `vfs` section) | the VFS over a memory backend (mount, stat, listing, positioned reads, a name that leads out of a folder refused), the `network.cfg` round trip (bug hunt 4: written mode 0600 under a 022 umask) and the share classifier (`shares_test`), the ZArchive positioned-read callback reading the same bytes as a file (`zarchive_callback_test`), `ps5::vfs` listing a virtual tree and `KeyCache` leaving a virtual `keys.txt` alone (`cemuvfs_test`); the title test then runs the scan, mount and save over the same build |

### 2.1 The guest test program (M4)

`ps5/tests/guest/` is a Wii U program of my own (C on wut; GPL-3.0-or-later; never packaged: the release
check allows only the package's own files). It prints one line per result on the console (OSReport):
`sum` lines (a checksum of each section's results: integer arithmetic, carry, logic, shifts and rotates,
compares, division edges, memory, compiled C; double, single, wide, estimates, conversions, compares;
paired singles and quantisation), `probe` lines (denormal inputs and outputs, `frsp`/`stfs`/`lfs` of a
denormal, the four rounding modes, NaNs, signed zeros, FPSCR), `value` and `check` lines (thread
ping-pong 2 × 10,000, a mutex 4 × 100,000, a condition variable, cores, join), `timer` lines (a 500 ms
sleep, a 10 ms alarm, a window) and `clock mark` lines once a second, then `end checks N failed N
checksum X`. `sum`, `probe` and `value` lines must be the same in every run and CPU mode.

- **Toolchain** (in `/opt`, never in the repository; versions in `deps.lock`): devkitPPC r51 built from
  devkitPro's buildscripts with `CPPFLAGS=-DSTDINT_LONG32=0` exported for the whole build (otherwise
  `uint32_t` is `unsigned long` and wut does not build), wut v1.9.2 and wut-tools v1.3.5 from source.
  devkitPPC is GPL-3.0 (gcc, binutils) with newlib's licences; wut is zlib; nothing of theirs is
  redistributed (the program links wut's static runtime but is never shipped).
- **Build:** `DEVKITPRO=/opt/devkitpro ps5/tests/guest/build.sh` → `ps5/tests/guest/build/cemu-guest-test.rpx`
  and `cemu-guest-test.txt` (toolchain and sha256).
- **PC:** the headless driver `ps5/tests/guest/host` (Cemu's core without wxWidgets, started as
  `CemuCommonInit` starts it, the RPX run through `CafeSystem::PrepareForegroundTitleFromStandaloneRPX`):
  `cmake --preset pc-core && cmake --build --preset pc-core`, then
  `build/pc-core/guest-test-host/cemu-guest-host --rpx ps5/tests/guest/build/cemu-guest-test.rpx --mode
  interpreter|singlecore|multicore --args clock=10 --out RESULTS`. `pc-ps5abi` is the same with
  `CEMU_PS5_ABI_ON_HOST` (the PS5's thunks and entry prologue in Cemu's recompiler); it prints the thunk
  count. The presets take their libraries from `CEMU_HOST_PREFIX` (here: glslang 16.7.0 built with
  `ENABLE_OPT=OFF`, as the distribution's SPIRV-Tools needs a newer libstdc++). Compare with
  `ps5/tests/guest/compare.py ps5/tests/guest/expected/pc-interpreter.txt RESULTS`.
- **The recompiler's own results:** Cemu compiles on its own thread while the interpreter runs the code, so a
  plain run's results are the interpreter's, or some of each on a busy machine. With `--args "clock=10 compiled=1"`
  the program first waits until its code is compiled; the results are then `expected/pc-recompiler.txt`'s
  (checksum `5b79dad40bdea461`, 9 sums other than the interpreter's: the file's head says why). The console's
  CPU Test Program does this in the recompiler modes.
- **How fast translated code is:** `--args speed=1` runs `src/speed_tests.c` alone: eight pieces of work, 25 times each, the
  shortest time and a checksum of the results. It compares two builds on one quiet machine, run by turns; it says nothing
  about the console. `--dump-code` writes each translated function to `WORK/dump/recompiler`.
- **Results (2026-12-21, Linux x86-64, Cemu `2a7f632d`):** `pc-core` and `pc-ps5abi`, each in Single-core
  interpreter, Single-core recompiler and Multi-core recompiler: 25 checks, 0 failed, checksum
  `830e6fe893cae4df`, the 87 lines identical in all six runs, clock drift −0.2 to −9.4 ppm over 10 s.
  `pc-ps5abi`'s recompiler modes made 3 thunks (54 lookups). On Linux the PC's guest fibers run with the
  creating thread's MXCSR (glibc's `swapcontext` switches it): 0x1f80; the denormal probes come out
  flushed by Cemu's own handling (`den-dmul 0`).
- **Bug hunt 3 (`pc-ps5abi`, strace of the run):** after the program is loaded, the run writes no file:
  no `PlayStats.dat` or `PlayDiary.dat` and no `shaderCache/` (Cemu's log says `Shader cache: not opened for
  a test program`); the only writes are the driver's own results file and, at a first run only, the empty
  `sdcard/` folder Cemu makes when wut's start-up mounts the SD card. 87 of 87 against
  `expected/pc-interpreter.txt` in all three modes. Under strace (a slower run) the recompiler modes gave 1
  or 2 different sums (`ps-arith`, `int-shift`) before and after the round's changes: see HISTORY.
- **Console:** copy the RPX to `/data/cemu/tests/cemu-guest-test.rpx` and set Debug › CPU Test Program (it
  runs once, at the next start), or
  `ps5/tools/run.sh --setting testing.cpu_test=1 --setting testing.cpu=multicore --until 'cpu test: (PASSED|FAILED)'`
  (§5.5). Fetch the boot log and run `compare.py` on it.

### 2.2 The test titles and the title mount test (M5)

`ps5/tests/titles/make-test-titles.py OUT --rpx cemu-guest-test.rpx --zarchive ZARCHIVE_TOOL` wraps the
guest test program (§2.1) as titles with made-up IDs (`00050000FFCE5x00`), names and keys, in every
format Cemu mounts: an extracted folder with update and DLC, the same with `Code`, `Content` and `Meta`,
a WUA with update and DLC, NUS with update and DLC, a WUD with its update installed in `mlc01`, a WUX,
and a WUD whose key is not in keys.txt. `OUT` gets `games/`, `mlc01/`, `keys.txt` and `titles.json` (what
each run must show), and the stamp `.cemu-test-titles`. `OUT` is emptied first, so the script refuses a
folder that holds anything but its own earlier output (no stamp) unless `--force` is given. The NUS, WUD and WUX use raw clusters; real ones use hashed clusters, which the
owner's own files test (§5.5a). The ticket's title key is encrypted with the common key read from
`src/Cemu/ncrypto/ncrypto.cpp` at the time the script runs (OPEN-QUESTIONS Q3, RISKS R18); nothing it makes is committed or
packaged.

The program's `system` section (`system=1` in each title's `cos.xml` arguments) reads `version.txt` and
`part.txt` through `/vol/content` (the update's must win over the base's), the DLC's file through
`/vol/aoc…` (`aoc=<id>`), and writes and reads back `cemu-test.txt` in its save, counting the runs.

`run-title-test.py WORK --host cemu-guest-host --rpx RPX --zarchive TOOL` makes them and runs
`cemu-guest-host --title-test --games WORK/titles/games` (the console's `frontend/TitleTest`, headless)
four times: **formats** (every title passed, the keyless one left out with "its disc key is not in
keys.txt"), **rewrites** (a second run in the same folder: the saves' count is 2 and the 16 files Cemu
keeps keep their inode and mtime; a third run: the count is 3, and those files and `PlayStats.dat` and
`PlayDiary.dat`, which the second run makes, keep theirs) and **keys** (keys.txt at mode 0200, the driver
run as `nobody`: the file is unchanged, the log has `keys.txt could not be read, and is left as it is`, and
the three discs are left out; in the same run a damaged `account.dat` is unchanged and the log has
`account.dat could not be read, and is left as it is`). Before them, **refusal**: `make-test-titles.py`
refuses a folder with a file it did not make and leaves it as it was. Results (2026-12-21, Linux x86-64, Cemu `2a7f632d`): `title test: 6 of 6 titles mounted,
6 of 6 test titles passed, 1 not listed, 126 mount lines; PASSED`; each title 30 or 31 checks, 0 failed,
checksum `830e6fe893cae4df`, 2.1 to 5.3 s; the executable 83285 bytes, FNV-1a `4b5cdf8417a98cb0`, read
through the mounts of every format; the keys case 4 of 4 with 3 left out.

### 2.3 The graphics test program (M6)

`ps5/tests/guest/gfx` is a second Wii U program of my own (C on wut, GPL-3.0-or-later, never packaged):
its shaders are written in the GPU's own code (`latte_asm.h`). `scene=2d` draws a scrolling textured panel
and twelve tinted half-transparent sprites; `scene=3d` two rotating lit cubes cutting through each other,
depth-tested, with a textured panel on top. Each frame's number is drawn as bars, and nothing depends on the
time, so picture N is the same in every run. `copy=1` also copies the texture into another surface each
frame (`GX2CopySurface`, done on the GPU thread while the core waits). `ps5/tests/guest/build.sh` makes
`cemu-gfx-test.rpx` with the CPU test: with devkitPPC's gcc 16.2.0 and wut v1.9.2, 77662 bytes, sha256
`acae4e56dacba56e…`, and the CPU test's `cemu-guest-test.rpx` 86430 bytes, sha256 `8ba48a623f25cb01…`.

`scene=capture` is a third scene, for Capture Frame, without a reference picture: `run-capture-test.py WORK --rpx
cemu-gfx-test.rpx --host HOST` captures frame 59 of each scene (`cemu-guest-host --draw-capture 60`), checks the
capture scene's draws, probe points, uniforms, vertices and textures against known values, replays each
draw on the PC with `ps5/tools/read-capture.py`, and checks that the 2d and 3d pictures of the captured frame
are still the references (the `frame capture` step of `run-host-tests.sh`).

`volume=1` copies five colors with `GX2CopySurface` into four slices of a 3D texture and into a 1D texture, neither used before,
and draws them side by side; `run-gfx-test.py` checks the five.
`levels=1` draws four textures whose levels come at different times, two of them without a base level; `run-gfx-test.py` checks
their colors before, right after and well after the change.
`strips=1` draws into one color buffer four times, clipped to all of it, nothing, two thirds and one third; `run-gfx-test.py` checks the three
stripes, and that Cemu made no texture without a height.

`scene=depth` draws, shows the depth buffer, tests and reads it in one draw and goes on drawing; with `loop=1` one draw also
writes the depth it reads. Its references, `gfx-depth.png` and `gfx-depth-loop.png`, were made with the build before
the depth buffers were compressed. `scene=depth` must be silent in Khronos' synchronization validation, and the log must name the one
depth buffer of `loop=1` as uncompressed and none without it. One message is left out: `VUID-vkCmdDraw-None-09002`, for which the layer
(1.3.275) takes the depth buffer's layout alone for a write.

`run-loading-test.py WORK --rpx cemu-gfx-test.rpx --host HOST` plays the test program as a title with a boot picture and looks at the
shader-loading screen: the picture the right way up, the name under it, on a first and on a second start.

`run-gfx-test.py WORK --rpx cemu-gfx-test.rpx --host HOST [--host OTHER]` runs it on Cemu's own
`VulkanRenderer` through `cemu-guest-host --capture 60` (a headless surface on the PC's driver; Mesa's
lavapipe with `VK_ICD_FILENAMES`), in the multi-core recompiler, and compares TV picture 60 of each scene
with `ps5/tests/guest/expected/gfx-2d.png` and `gfx-3d.png` (lavapipe's pictures), and the hosts with each
other, pixel for pixel. Then the 3D scene three times in one process, each on a new renderer (a game, the
library, the next game), and three times more with an error thrown on the GPU thread at the first run's
picture 30 (`--fault-at`): that run must be stopped and its renderer deleted, and the next ones must give
the reference picture. Then `--first-run KIND` makes the first of two runs go wrong in other ways, and the
second must give the reference picture: `copy-fault` (an error on the GPU thread inside a surface copy a
core waits on, with `copy=1`), `stop-after:0`, `:100` and `:400` (the title stopped that many ms after the
host's first look at it, about 3 s after the start, while the GPU thread may still be starting),
`renderer-fault` (an error while the renderer starts) and `damaged-rpx` (an executable of junk bytes). A run
that does not end within its time limit fails the test, so a hang is a failure.
`run-host-tests.sh` runs it when lavapipe and Pillow are there, with lavapipe's ICD file
(`/usr/share/vulkan/icd.d/lvp_icd.json`, or `CEMU_PS5_LAVAPIPE_ICD`), and the test prints the driver's
version next to the references' (`expected/lavapipe.txt`): another Mesa can differ by a few pixels.

Results (2026-12-21, Linux x86-64, Mesa 25.2.8 lavapipe; the `gfx:` lines kept in
`ps5/tests/guest/results/2026-12-21-host-tests-gfx.txt`): `pc-core` and `pc-ps5abi`, each scene against the
reference and the two hosts against each other: 0 of 921600 pixels differ (1280x720). In one process: 3 of 3
runs the same picture on both hosts (resident memory +28 MiB from run 1 to run 3 on each). The fault run:
run 1 stopped at picture 30 with its renderer deleted, runs 2 and 3 the reference picture (0 differ), the
process went on. Each `--first-run` case on both hosts: run 1 ended as expected and run 2 gave the reference
picture (0 differ); Cemu's own log showed `GPU thread: 1 queued command(s) dropped after the error` for
`copy-fault` and `The title was stopped before its GPU thread finished starting` for `stop-after:0` and
`:100`. Ten runs in one process (`pc-core`, `ps5/tests/guest/results/2026-12-21-cycles-10-pc-core.txt`):
the same picture each time, resident memory 268 MiB after run 1 and 328 MiB after run 10 (+60 MiB over nine
runs, about 7 MiB a run; runs 7 to 10 at 320, 318, 325 and 328 MiB). Before M6's fix in
`LatteRenderTarget_unloadAll`, every run after the first drew nothing (HISTORY, M6).

On the console the same program runs from Debug › Graphics Test Program (§5.8a), and
`run-gfx-test.py --compare expected/gfx-3d.png gfx-3d.png` compares its pictures with the PC's: another GPU
rounds differently, so it passes when at most 0.5% of the pixels differ by more than 8 of 255.

### 2.4 Audio, controller and pause (M7)

Four parts of `run-host-tests.sh` cover M7 without the console:

- `audio` drives `platform/ps5/audio/AudioStream` (the ring `PS5AudioAPI` owns per port) on a simulated
  clock.
- `input` checks `platform/ps5/input/PadMath`, the maths between a DualSense sample and what Cemu's SDL
  controller would give.
- `input profile` runs `cemu-guest-host --input-test`: Cemu's InputManager with the PS5 pad controller on a
  stand-in pad, through Cemu's VPAD controller, with the profile saved and read back. Then the launcher's own
  services on two stand-in pads: a second controller, the named profiles, and the account (a rename inside
  the Mii's data, Mii files good and bad, accounts made and deleted, a save cut short, an unreadable file).
- The `pause` and `gfx` sections pause the CPU and graphics test programs for 1.5 s mid-run. The CPU program
  still matches the PC's results (87 of 87), and the graphics program's picture 60 is still the reference's.

What the PC cannot show is left to §5.9: the console's audio clock, its AudioOut, the DualSense's real
values and the PS button's menu.

### 2.5 The crash report's guest lines, and every emulated controller

- `crash report` runs the CPU test program with `crash=1` (`ps5/tests/guest/src/crash_tests.c`) on the
  pc-ps5abi preset's `cemu-guest-host --crash-report`, once in the interpreter and once in the multi-core
  recompiler. A thread named "crash test" calls three functions deep a reader of a field at offset 0x18
  through a null pointer. The driver's SIGSEGV handler writes the same guest lines the console's crash report
  writes (`diag/GuestCrash.cpp`), and `ps5/tests/guest/check-crash-report.py` checks them against the
  program's symbols: the process ended on SIGSEGV, the thread and its stack, the guest address `0x00000018`
  with "Cemu maps nothing below 0x00010000", IP in the reader (interpreter) or the recompiled guest function
  being the reader (recompiler), the load of that field among the instructions written, the stack, the thread's
  last library call with its result, the last files, LR in its caller, the backchain through levels 2 and 1 to the thread's
  function, and upstream's thread list with "crash test" RUNNING.
- `loops` (`ps5/tests/guest/run-loops-test.sh`, `loops=KIND` of the CPU test program, `src/loop_tests.c`) runs loops and
  library calls that must not keep an emulated core for themselves, in both recompiler modes: a wait whose only way back is
  a jump through CTR, spin locks released by a thread that does not hold them, a wait for `AXUserBegin` during a sound frame.
  Then a wait whose only way back is a return, which the recompiler does not check at first: `--stuck-watch` must report
  the core and end the loop while the title runs, and without it the title's end must take the core out of the loop.
  `--hold-core-at` keeps the core in host code: the title's end must give up instead of waiting.
  `patched` runs a function that a community patch gives a call right in front of its return. `entered` has functions that are
  entered at a conditional branch with every register in use: the recompiler's thread must come back from them, or the title's end waits for it.
- `input profile` (`cemu-guest-host --input-test`) also sets player 2 to each emulated controller on a
  stand-in DualSense: the Pro Controller, the Classic Controller (Cemu's SDL layout, a press), and the
  Wiimote (no extension at first, A, B, 1 and 2, the D-pad turned for sideways play, the touch pad as the
  pointer, the upright D-pad and the Nunchuck's C, Z and stick with a Nunchuck). Each one's
  `controller1.xml` is written and read back; the Wiimote's keeps `<type>Wiimote</type>` and its
  `<device_type>`.
- `ui preview` steps Controller 3 through Cemu's list (Disabled, Wii U GamePad, Wii U Pro Controller, Wii U
  Classic Controller, Wiimote), attaches the Nunchuck, and checks that no third GamePad is offered.

An example of the guest lines (multi-core recompiler, from the host test):

```
==== Cemu stopped: SIGSEGV (invalid memory access) ====
  signal 11, code 2, fault address 0x00007fbda4800018
  guest: PPC core 1, thread 0x10005970 "crash test", stack 0x100112c0..0x100212c0
  guest: the fault is at guest address 0x00000018 (memory base 0x7fbda4800000): no guest memory: Cemu maps nothing below 0x00010000 (a null pointer's field)
  guest: the host was in recompiled code: guest function 0x020004c0..0x020004c8 = cemu-guest-test + 0x4c0 (file address 0x020004c0); host code 0x7fbda024a848 + 0xc
  guest: the recompiler keeps the guest registers in host registers: IP, LR and the registers below are as last stored, the faulting instruction is within the function above
  guest: IP 0x02003a24 LR 0x020004d8 Thread 0x10005970
  guest: IP = cemu-guest-test + 0x3a24 (file address 0x02003a24)
  guest: LR = cemu-guest-test + 0x4d8 (file address 0x020004d8)
  guest: r0 =02000510 r1 =10021280 r2 =00000000 r3 =00000000 r4 =10021128 r5 =00000002 r6 =00000065 r7 =00000072
  ...
  guest: CTR 0x00e00210
  guest: backchain from r1 0x10021280 (each frame's saved LR):
  guest:   #0  sp 0x10021288 lr 0x02000510  cemu-guest-test + 0x510 (file address 0x02000510)
  guest:   #1  sp 0x10021290 lr 0x02000548  cemu-guest-test + 0x548 (file address 0x02000548)
  guest:   #2  sp 0x10021298 lr 0x0200064c  cemu-guest-test + 0x64c (file address 0x0200064c)
  guest:   #3  sp 0x100212b8 lr 0x00e00240  TRAMPOLINE_AREA + 0x240
  guest: PPC threads (10):
  guest:   0e311b20 Ent 00e00244 IP 00e00244 LR 00e00240 WAITING   Aff 100 Pri 32 Name {SYS Thread Terminator Core 0}
  ...
  guest:   10005970 Ent 02000570 IP 00e00178 LR 0200062c RUNNING   Aff 010 Pri 80 Name crash test
==== end of the report ====
```

On the console the guest lines follow the host's registers and stack, before `==== end of the report ====`.
The "file address" is where the instruction is in the executable as built (its ELF, or a disassembly of the
RPX), whatever address Cemu loaded it at.
### 2.6 The GamePad's screen, graphic packs and the In-Game Menu (M8)

- `gfx` (`run-gfx-test.py`) has a GamePad scene: the test program with `drc=0` (the game draws no GamePad
  picture), `drc=1` (every frame) and `drc=2` (every second frame), each shown with the GamePad's screen on
  the TV (`cemu-guest-host --show-gamepad`, `--shown`). Before the fix 90 of 90 TV images were black with
  `drc=0` and 45 of 90 with `drc=2`; after it, none, and each shown picture matches
  `expected/gfx-gamepad-on-tv.png` or `expected/gfx-gamepad-held-on-tv.png` with 0 pixels differing.
  `--gamepad-only` runs just these and the pack cases.
- `gfx` also runs the test program with a graphic pack (`ps5/tests/guest/gfx-pack/render-2x`, a
  `TextureRedefine` that renders 1280x720 at 2560x1440): off, the picture is `gfx-2d.png` and the result line
  says `graphic packs: 1 loaded, 0 on`, `rendered at 1280x720`; on (`--enable-graphic-packs`), it is
  `expected/gfx-pack-2x.png`, `1 loaded, 1 on`, `rendered at 2560x1440`.
- `data folder` (`data_folder_test.cpp`) moves a made-up data folder between two folders of one drive and to
  another file system (`/dev/shm`), stops it, cuts it off, cancels it and begins it again, and compares every file.
- `game settings` (`game_settings_test.cpp`) checks the file of a game's own settings, what follows Settings and
  what does not, and a damaged file; the page is in the preview (`FakeGameSettings`).
- `perf` (`perf_stats_test.cpp`) checks the boot log's `perf:` and `slow:` lines: a wait inside another counts once, the
  percentiles, no picture's time over a pause, the pace a game holds and the speed against it. `gfx` checks each run's lines.
- `shader caches` (`shader_cache_test.cpp`) merges a downloaded cache into a player's: nothing of theirs is lost, and a
  refused, broken or cancelled one changes nothing.
- `phone` runs Phone GamePad's server with its page in a real browser as a phone (`phone/run-phone-test.js`, under the address
  and the thread sanitizers), then with a running game (`run-phone-game-test.py`), and measures what it costs a game that
  streams 20 MiB/s of its files, from the disk and from a Samba share (`run-phone-performance.py`; `--link 200,2` puts the
  phone and the share on one line of 200 Mbit/s and 2 ms).
- `gfxpack` (`gfxpack_test.cpp`) checks the download's JSON reader, the ZIP reader and the install
  (a release replaced only once whole, the old packs kept on a failure, `version.txt`); with a copy of the
  community release on the disk it extracts it whole (1491 files, 410 `rules.txt`).
- `ui preview` drives the In-Game Menu with a stand-in for the game (`FakeInGameServices`): each tile, each
  page, a preset that needs a restart, Triangle's choosing of More and its saved line, Screenshot, Save
  Boot Log and Restart Game; and the launcher's Community Patches page, the download's stages, and Graphic Pack
  Folders (`FakeGraphicPacks`).
- `settings` checks the In-Game Menu's entries as it checks the Settings' rows (Cemu's words where they are
  Cemu's, Cemu's style where they are written).

## 3. Console test procedure (common)

These follow the `ps5-console` skill:

1. The console is idle (`ps5vkctl procs` → `count=0`), and only one job runs at a time.
2. Deploy what was built (`deploy-title-folder.py`) and check the build identity in the boot log.
3. Launch through `ps5/tools/run.sh` (deploy-title-folder.py and run-title.py; not yet run against a
   console). Test parameters are the Debug settings, passed for one run as `--setting NAME=VALUE`: the tool
   puts them in `test-run.txt` in the title folder, which the title reads at start and deletes (the Crux2
   shape), and a run asked for this way writes its boot log, which the tool fetches. The tool deletes the
   console's `cemu-boot.log` (and `.previous.log`) before the launch, and the title streams a requested
   run's log to the file from the moment it reads the request, so a hang or a kill still leaves this run's
   log. A crash is symbolised with the ELF of the build whose identity `dist/` holds.
4. The run ends through the title's own exit: a frame or time budget. `kill` is only a watchdog. Never
   force-close at high resolution.
5. Fetch `cemu-boot.log` (+ `capabilities.txt`, screenshots), symbolise any crash, and record the result.

## 5. Per-area console tests

| § | Area | Procedure | Pass |
|---|---|---|---|
| 5.1 | Clean build | Fresh clone, `bootstrap.sh`, `check-sources.sh`, `build-deps.sh`, `build.sh` (proposed) | builds; identity has no dirty flag; pins = `deps.lock` |
| 5.1a | Platform (M2) | `ps5/tools/run.sh --setting testing.selftest=platform --until 'selftest: end'`, then `ps5/tools/run.sh` twice more with no setting | the boot log's `selftest:` lines: guest memory and jump table outside the GPU windows, MEM1/MEM2 committed, executable memory ran, 10⁶ fiber switches with MXCSR kept, the counter's rate believable and within 2000 ppm of the kernel's clock, the title list scanned from `games/`, the bytes written; `selftest: end (N checks, 0 failed)`. On the last run, `storage: exit: the session wrote N bytes` shows N ≤ 65536 besides the boot log's own bytes (listed apart, as `boot log N`; a harness run streams its log from the start), no `settings` or `title list cache` bytes when nothing changed, and `core: shut down` before the exit (started from the home screen with Boot Log: When Needed, the boot log is not written either) |
| 5.1b | Display (M3) | (1) `ps5/tools/run.sh --setting testing.selftest=platform --until 'selftest: display end'`; (2) `ps5/tools/run.sh --setting testing.capability_dump=1 --fetch capabilities.txt`; (3) `ps5/tools/run.sh --setting testing.display=1080p --setting testing.screenshot=1 --fetch cemu-screenshot.png`; (4) `ps5/tools/run.sh --setting testing.seconds=1800 --timeout 2000`; (5) launch with no setting, move through the launcher with the pad and press Quit; then change Settings › General › Clock, leave the category with Circle, close the title from the PS button (Close Application), and start it again; (6) 120 Hz (Graphics › Refresh Rate; a TV that takes 120 Hz, then one that does not): (6a) `ps5/tools/run.sh --setting testing.refresh=120 --setting testing.selftest=platform --until 'selftest: display end'`; (6b) the same with `--setting testing.vrr=1` on a TV with VRR; (6c) on the console, set Settings › Graphics › Refresh Rate to 120 Hz, leave Settings, Quit, start the title from the home screen and look at the TV's own refresh-rate readout; quit, then start it again holding L1 and R1 until the launcher shows; (6d) step (6a) on a TV without 120 Hz | (1) `display: surface 1: 3840x2160 at 59.94 Hz`, `selftest: display end (N checks, 0 failed)` with the rate within 57–61 fps (measured from frame 60 to frame 601), the mode cycle to 1080p and back making two surfaces, direct memory not falling by more than 200 MiB; the `display: frames` lines' median ≈ 16.68 ms and p99 within a frame; (2) `capabilities.txt` lists every item of FEASIBILITY §3.1, each forced feature present or with a decision; (3) the screenshot is 1920x1080 and shows the launcher; (4) the `memory:` lines every 60 s show no growth in direct memory over 30 minutes; (5) the pad moves the focus, `core: shut down` and a clean return to the home screen; after the close from the PS button the Clock keeps its new value, and `/data/cemu/config/settings.xml.bak` (FTP) holds the settings from before the change; (6a) `display: 120 Hz is asked for` naming the title folder's `sce_sys/param.json` with `attribute3 0x80040: 120 Hz declared`, `display: surface 1: 3840x2160 at 119.88 Hz`, `display: refresh rate: 120 Hz asked for; declared yes … granted yes; the display runs at 119.88 Hz`, the `display: first 600 frames at 119.88 Hz (8.34 ms a refresh)` line with the median ≈ 8.34 ms and p99 within 12.5 ms, `selftest: display: ok: the surface's rate is 119.88 Hz` and `… holds the display's rate` at 114–122 fps, 0 failed; (6b) `display: sceVideoOutVrrUnpegFromFixedRate found` and `VRR on` in the refresh-rate line (or `refused`: the TV or the firmware did not take it, and the picture stays at a fixed 119.88 Hz); (6c) the TV reports 120 Hz; with L1 and R1 held: the picture comes at 60 Hz, the launcher shows "L1 and R1 were held at startup, so the refresh rate is set to 60 Hz.", Settings › Graphics › Refresh Rate reads 60 Hz (recommended), and the boot log has `display: L1 and R1 were held at start: 60 Hz for this start and the following ones`; (6d) `granted no (59.94 Hz)`, `display: surface 1: 3840x2160 at 59.94 Hz`, and the self-test passes at 57–61 fps |
| 5.5b | Network shares, USB drives, Settings › Folders (shares/USB/folders) | With a USB drive (exFAT) holding a game folder plugged in, and a PC or NAS on the network sharing a folder of games over SMB and another over NFS: (1) start the title; (2) in Settings › Folders › Network Shares, add the SMB share — type the server and share on the on-screen keyboard, press Test Share, then Save — and the NFS share the same way; then add a share without typing: on the form's Server row press Triangle (Find Servers), pick the PC/NAS, move to Share / Folder and press Triangle (List the Shares), pick the share, then Test Share; also press Circle while Find Servers says "working...", and Triangle on Share / Folder of a new share before a server is given; (3) in Game Paths, add a folder on the USB drive and a folder on a share with the browser; leave Settings; (4) in Library, look for a game on each; open one from the USB drive and one from the share (Game Information shows its contents and mount paths); (5) Settings › Folders › System Files: pick `keys.txt` from the USB drive, then a shared font from a share, then restore the font (Square, then Square again); (5a) in Custom MLC path, choose a folder on the share (refused), then one on the USB drive; quit, unplug the drive and start again; plug it back; (5b) a USB drive with a `wiiu` (or `games`, `cemu`) folder of games at its top and another game folder elsewhere on it; (5c) a password typed with symbols and a space on the keyboard (L1); (6) with Search USB Drives on, quit and relaunch 30 times; (7) start a read from a share, then pull the drive / stop the share mid-use; (8) replace a file on the exFAT USB drive (the move-aside path) | (1) the boot log's `sandbox:` lines show the elevation was asked for and `elevated` (or `not elevated` with the reason; `WARNING ... ok_unbalanced` if the helper is an old one), `the title folder is /data/homebrew/PPSA99250 (it holds the eboot.bin that runs)` or the name that reaches it, `drives:` with each drive's label and root, and `shares:` the mounts from `network.cfg`; after the elevation the title still finds its `resources/` (fonts, logo) and `sce_sys/param.json` (120 Hz is still offered), and the boot log keeps being written; `network.cfg` is mode 0600 (FTP listing); (2) Test Share says "It works: Cemu can read the share." for each, or names what the server answered; Find Servers shows "The file servers on this network" with the PC/NAS as "name  (ip, SMB and NFS)" (or "ip  (SMB)"), and picking it fills the Server (and the Type when it offers one kind only); List the Shares shows the server's shares (an NFS server's exports), the one picked fills Share / Folder with the hint to add the games' folder, and Test Share then says it works; Circle stops "working..." and the form stays; with no server, "Give the share's server first."; the shares are saved to `network.cfg` and mounted at `/smb/<name>`; (3) the browser lists Console Storage, each USB drive, Internal Storage / M.2 Storage where the console allows them, and each share; a folder on a share shows "Reading the folder..." first and Circle leaves at once; "Choose This Folder" adds the folder; (4) each game is listed and its parts mount from `/mnt/usb…` and `/smb/…`; (5) `keys.txt` is copied into `/data/cemu` and the font into the MLC atomically (no `.new` left); the keyed discs appear in Library without a restart; the first Square asks, the second deletes the copied font, and Cemu's font is used again; Restore is not offered for a file put there by FTP; (5a) the share is refused with a message, the USB folder is taken (a `.cemu-write-test` is not left behind); unplugged, the start logs `init: the Custom MLC path ... cannot be used: ...; the default MLC ... is used for this start (the setting is kept)` and starts; plugged back, the next start uses it; (5b) only the named folder's games are listed (the boot log's `init:` lines name the folders scanned), not the other one; (5c) the share works with the password; the boot log never shows it; (6) no crash, no root-vnode drain across the 30 cycles (the console stays up: the elevation refcount trade); (7) the read ends or fails cleanly, no hang and no crash, and the folder scan ends quietly (a pulled drive is not a throw); (8) the file is replaced and verified in place, the old one not left behind |
| 5.2 | Packaging | `package.sh`; `ps5-native-tool self --inspect`; notices check; forbidden-file scan | all pass; one ZIP + `SHA256SUMS` in release mode |
| 5.3 | Startup | Launch; read the boot log | splash hidden; MXCSR lines (main `0x1f80`, core threads `0x9f80`); paths; memory map placed; clean exit to home |
| 5.4 | Vulkan init + capability dump | Debug › Capability Dump (or `testing.capability_dump=1`, 5.1b) | file lists the instance/device version, every extension and feature of FEASIBILITY §3.1, BC1–5, D24S8, heaps, present modes, `present_wait`; forced features present |
| 5.5 | JIT execution (M4) | The guest test program (§2.1) copied to `/data/cemu/tests/`; for each MODE of `interpreter`, `singlecore`, `multicore`: `ps5/tools/run.sh --setting testing.cpu_test=1 --setting testing.cpu=MODE --until 'cpu test: (PASSED\|FAILED)' --timeout 600`, then `python3 ps5/tests/guest/compare.py ps5/tests/guest/expected/EXPECTED.txt cemu-boot.log`, EXPECTED `pc-interpreter` for `interpreter` and `pc-recompiler` for the other two; the clock over 10 minutes: `--setting testing.cpu_test_clock=600 --timeout 1200` in `multicore`; DAZ A/B: `multicore` again with `--setting testing.denormals=zero`; Debug › CPU Test Program set on the console, the title started from the home screen, then started again; Debug › CPU Test Program set again, the title started holding L1 and R1 until the launcher shows; then a 30-minute soak in `multicore` (`testing.cpu_test_clock=1800 --timeout 2400`) | `cpu: CPU > Mode: …; the next title runs as` the mode asked; `cpu test: … exited …; passed: 25 checks, 0 failed, checksum 830e6fe893cae4df …` (`5b79dad40bdea461` in the recompiler modes) and `cpu test: PASSED`; `compare: 87 of 87 the same` (DAZ on: the `den-*` probes may differ, nothing else); from the home screen: `cpu test: Debug > CPU Test Program runs once: turned off and saved` before the program, Settings › Debug › CPU Test Program reads Disabled in the launcher, and the second start has no `cpu test:` lines; with L1 and R1 held: `display: controllers at start: … L1 and R1 are held`, `cpu test: … turned off and saved`, `cpu test: skipped: L1 and R1 were held at start`, 60 Hz; no `shaderCache` or `pdm` file changed by a CPU test run (FTP listing before and after); `jit:` lines at `program start`/`program end` show in the recompiler modes thunks > 0, exec bytes > 0, the jump table's committed KiB > 0, and each core on its processors with MXCSR's FTZ bit (0x8000) set and DAZ (0x0040) clear, e.g. `0x9f80` (DAZ set with the DAZ run); the clock line's drift within ±1000 ppm over 600 s; no crash in the soak |
| 5.5a | Title formats, updates, DLC, saves, system (M5) | On the PC: `make-test-titles.py OUT` (§2.2). By FTP: `OUT/games/*` into `/data/cemu/games/`, `OUT/mlc01/usr/title/0005000e/ffce5500` into `/data/cemu/mlc01/usr/title/0005000e/`, and `OUT/keys.txt`'s key line added to `/data/cemu/keys.txt`. (1) `ps5/tools/run.sh --setting testing.title_test=1 --until 'title test: .*(PASSED\|FAILED)' --timeout 900`; (2) the same again; (3) keys.txt set to mode 0200 by FTP (`SITE CHMOD 200`), run (1) again, then mode 0644; (4) start with no setting: Library, Right to Saves; a test title's Game Information; Settings › Account; (5) the owner's own extracted, WUA, WUD, WUX and NUS games (with an update and DLC where there is one) in `games/`, then run (1) | (1) the `system:` block: `IOSU started`, `mlc01 created` (a first start) or `found`, `accounts: 1; active 80000001`, the shared fonts from `resources/sharedFonts` (or `mlc01` when the owner's own are there), `keys.txt found: N disc keys` (Cemu's example key not counted), `online: off (Cemu's online features: the account's network service and the icon downloads; a game's own network traffic is separate)`; for each test title its `title test:` parts (base, update, DLC with format and path), its `mount:` lines (`/internal/current_title/code/`, `/vol/content`, the update over the base, `/vol/aoc…` for the first DLC, `/vol/save/`, `/vol/storage_mlc01`), `executable code/cemu-guest-test.rpx: 83285 bytes, fnv1a 4b5cdf8417a98cb0, an RPX header` and `exited: passed: 30 checks` (31 with DLC) `, 0 failed, checksum 830e6fe893cae4df`; `title test: not listed: …/no-key.wud: keys.txt has no key for this disc`; `title test: 6 of 6 titles mounted, 6 of 6 test titles passed, 1 not listed, … PASSED`; (2) `mlc01 found`, the saves' runs 2, and by FTP listing before and after: no new mtime on `title_list_cache.xml`, `account.dat`, `persisid.dat`, the saves' `meta/` (`PlayStats.dat` and `PlayDiary.dat` are made by the second run; a third run in the same folder must not write them again); the session's bytes in `storage: exit` with no `title list cache` bytes; (3) keys.txt the same size and contents after, `keys.txt could not be read, and is left as it is` in the log, the three discs not listed (if the title reads it anyway at 0200, the console ignores the mode: RISKS R26); (4) Saves lists the six saves with `Cemu Test …` names, the accounts and sizes; Game Information shows Save data and the Contents list; Account shows `default`, PersistentId `80000001`, Network Service Offline; (5) each game with its parts, its `mount:` lines and its executable's RPX header (they are not started: M6); a hashed disc or update is read |
| 5.6 | Shader compile, cold cache, write budget | Delete the RADV cache and Cemu's caches; boot T2/T3 (GS- and pipeline-heavy); play 10 min; repeat warm | no hang; skipped-draw and sync-compile counts logged; emulation speed held (§6 metric) while compiling; bytes written per writer logged; with the driver pipeline cache off, the warm second boot's pipeline-ready time equals that with it on, within spread (else re-enable as write-once) |
| 5.7 | Game boot | T1–T10 each to gameplay | reaches gameplay; boot log names format, update, DLC |
| 5.8 | Rendering correctness | Fixed scenes per title captured on PC Cemu (same revision, same settings, native resolution) and on PS5 (*Testing › Screenshot at N s*) | visual match (no missing effects or corrupted geometry); differences investigated, never tolerated silently |
| 5.8a | First game boot (M6) | Copy `cemu-gfx-test.rpx` (§2.3) to `/data/cemu/tests/` and the test titles of §5.5a to `games/` as there. (1) Delete `/data/cemu/cache/radv` and `/data/cemu/cache/shaderCache` by FTP (RADV's and Cemu's caches), then `ps5/tools/run.sh --setting testing.gfx_test=1 --until 'gfx test: (PASSED\|FAILED)' --fetch gfx-2d.png --fetch gfx-3d.png --timeout 300`; `python3 ps5/tests/guest/run-gfx-test.py --compare ps5/tests/guest/expected/gfx-2d.png gfx-2d.png`, the same for `gfx-3d.png`; (2) the same run again (warm caches); (3) Debug › Graphics Test Program set on the console, the title started from the home screen; (4) Graphics › Refresh Rate at 120 Hz on a TV that takes it, then run (1) again and read the `display:` frame lines and the `game: ended` lines; (5) start with no setting, press Play on a test title, wait 10 s, open the In-Game Menu (Options), Resume, open it again, Return to Library; then Play on another test title and Return to Library; repeat until ten games have run; then Play once more and press Options, Down, Cross at once before the game's first picture, then again as soon as the menu shows on Cemu's shader-loading screen (a game with a shader cache), Return to Library, and Play another game; (6) GPU-fault safety: only with the owner present and the console at 1080p (never at 2160p), a game known to stop with "Failed to allocate descriptor sets" or similar, Play and wait; if the console stops answering, power it off from the button. The In-Game Menu cannot help with a GPU that stops answering: Return to Library waits for the GPU's work to end (RISKS R08), so it hangs too | (1) `game: the program /data/cemu/tests/cemu-gfx-test.rpx (scene=2d …)`, `game: prepared`, `game: renderer made in N ms; swapchain WxH`, `game: first picture N s after the start` (no hang with the empty caches), `game: TV picture 60 … written to …/gfx-2d.png`, `game: ended (it ended by itself)`, the same for 3d, `gfx test: PASSED`; `--compare` passes for both (at most 0.5% of the pixels differ by more than 8); (2) the same, a shorter first-picture time; (3) `gfx test:` lines, Debug › Graphics Test Program reads Disabled afterwards, and the launcher shows; (4) `display: refresh rate … 119.88 Hz` and the game's pictures at 59.94 a second: each scene's `game: ended (it ended by itself) after N s, M pictures (R a second from the first to the last)` with R ≈ 59.9 (the program draws each frame; its runs are too short for the 60-second `game: N pictures in the last 60 s` line, which step (5)'s games give after a minute); the launcher afterwards at 119.88 Hz again; (5) for each game `game: Play: title …`, `game: the in-game menu is open`, `game: Resume`, `game: Return to Library: the title is shut down`, `game: ended (Return to Library) … the title is shut down`, `game: memory at the end` with direct memory back to within 64 MiB of the first game's, the library shown on the same tab with that game focused; no crash in ten games (if a second game does not draw, does not start or memory grows past that, the fallback of RISKS R14 is decided); the press before the first picture does nothing (no `game: the in-game menu is open`), the menu shows on the loading screen, Return to Library from there ends that game (`The title was stopped before its GPU thread finished starting` when it was still starting), and the next game starts and draws; (6) `GPU thread: stopped by an error: …`, `game: the GPU thread stopped on an error` with `boot log: written to …` right after it (before the title is shut down), `GPU thread: N queued command(s) dropped after the error` when a core was waiting on one, the launcher with "The game stopped" and the error; or, for a GPU that stops answering, `GPU: command buffer N not finished after 2 s (still waiting)`, then at 10 s `boot log: written to … ; later lines follow as they are logged`. If a game needs a second descriptor pool, `[vulkan] descriptor pools full … pool 2 added` is followed by `boot log: written to … (a descriptor pool was made mid-game)` |
| 5.9 | Audio and controller (M7) | Over FTP, set `/data/cemu/config/settings.xml` aside first. Have a PC with Cemu at the same revision and a DualSense on USB (SDL), with the same game. (1) Start the title with no setting, and Play a game with sound for 30 minutes of play (not the menu); then Return to Library. (2) In a cutscene with a clear hit, clap or cut, film the TV at 240 fps with a phone. Do it once at Settings › Audio › Latency's default, and once at its largest. (3) Open the In-Game Menu with Options in the middle of music; wait 60 s; Resume. Do it ten times, then once with the PS button: Home, then back to the game. (4) Gyro: in Cemu's Input settings for player 1 (Settings › Controls › Input settings › Controller 1), turn Use motion on. In a game that aims with the GamePad's motion, turn the DualSense 90° left, then 90° up, slowly. Do the same on the PC with the DualSense over SDL from the same place. (5) Touch: In-Game Menu › Show the GamePad Screen, in a game whose GamePad screen has buttons near its edges and corners. Touch each on the touch pad where it lies on the GamePad's 854×480 screen (a ruler on the pad: the boot log gives the pad's size). Press the pad down: that is the GamePad's + (or −) button, not a touch. (6) Rumble: set Rumble to 50% and play a game that rumbles; then 0%. (7) Settings › Audio: Gamepad Device DualSense Speaker, Gamepad Volume 100%; play 5 minutes. (8) Two DualSenses: Play; the second is player 2's Pro Controller. Return to Library, remap one button in Input settings, leave with Circle, and Play another game (the second game in the same run). (9) A game that shows the Wii U keyboard: type a name with symbols, delete, and press R1. (10) Graphics › Refresh Rate 120 Hz: play 2 minutes and pause once | (1) at the game's start: `audio: Cemu's audio settings: TV Default Device, Stereo, 50%; Gamepad Disabled, 0%; latency 24ms` (Cemu's defaults), `audio: AudioOut ready (0)`, `audio: audio output open: 48000 Hz, 2 channel(s) in, 2 out, latency N block(s) (… ms), grain 256 frames`, and `input: player 1: user 0x…, pad handle …`, `input: player 1: Wii U GamePad on DualSense 1, connected (the default, not saved; rumble 0%, motion off)` at the launcher, then at Play `input: player 1: Wii U GamePad on DualSense 1, connected (the game starts, no profile saved; …)` (`…, profile controller0.xml; …` once Input settings has saved one), `input: the game reads GamePad 0 from Cemu's controller`, and at the first button pressed in the game `input: the game got its first GamePad press (buttons 0x…)`; the game answers the pad (a `… no player is a Wii U GamePad` line, or no `input: the game reads` line, is a failure); no `audio: N underrun(s) in the last minute` line once the game plays at full speed (one at the start is allowed, while the game is still loading); at the end, `audio: audio output closed after ~1800 s: … 0 underrun(s)` in steady state, and `most queued` ≤ the latency + 5.3 ms; (2) on the film, the sound is within one video frame (16.7 ms at 60 Hz; 4 frames of film) of the picture, and no later than on the PC at the same latency; (3) `game: paused (the in-game menu)` and `game: resumed after 60.x s (Resume)` each time; the music carries on from the note where it stopped, with no burst or skip; no underrun counted for the paused minute (`N grains paused` grows); the PS button gives `game: the console's menu is over the game; the in-game menu is open` and the game is paused when you come back (or `game: the console's status answers …` if the console's call failed: then the PS button does not pause, and it goes in RISKS); (4) the aim turns the same way and by the same amount (within 10%) on both, about each axis; (5) each touch lands on the button under it, within 2% of the screen (17×10 pixels); the press is the button; (6) the pad rumbles where the PC's would at 50% and not at 0%; the boot log says `rumble 50%`; (7) `audio: DualSense speaker open: … 1 out …` and the GamePad's sound from the pad, or `audio: the DualSense speaker could NOT be opened (…)` (RISKS R36); (8) `input: player 2: Pro Controller on DualSense 2 (…)`; the light bars show each player's colour; the remapped button holds on the second Play (`controller0.xml` written once, at leaving), and the second game gets its own `input: player 1: …, profile controller0.xml`, `input: the game reads GamePad 0 …` and first-press lines and answers the pad; (9) `game: the software keyboard is up`, the text as typed in the game, `… is gone` after R1; (10) the `display:` lines at 119.88 Hz with the game's pictures at 59.9 a second before and after the pause |
| 5.9a | Every emulated controller (Wiimote, Classic Controller) | Two DualSenses. (1) Settings › Controls › Input settings › Controller 2: on Emulated controller press Right until Wii U Classic Controller; Circle. Play a game that takes a Classic Controller (most that take a Pro Controller do), press buttons and sticks; Return to Library. (2) Controller 2 again: Right to Wiimote; Circle. Play a game that is played with a Wiimote held sideways (a side-scrolling game for several players): move with the D-pad, run and jump with Square and Cross, pause with the touch pad's right half. (3) Controller 2: Extensions: Nunchuck on (Cross), and look at the D-pad rows; Circle. Play a game that wants a Wiimote and Nunchuck, and one that points with the Wiimote: move a finger on the touch pad. (4) Extensions: MotionPlus on, and Use motion Enabled; a game that uses MotionPlus. (5) Controller 3: Right from Disabled while players 1 and 2 are Wii U GamePads (set Controller 2 to the GamePad first) | (1) at Play `input: player 2: Wii U Classic Controller on DualSense 2, connected (the game starts, profile controller1.xml; …)`, `input: player 3: Disabled (the game starts; no DualSense 3 connected)` (and 4), `input: the game reads Wii controller 0 (KPAD) from player 2's Wii U Classic Controller` and `input: the game got its first press of Wii controller 0 (buttons 0x…)`; the game answers. A game that reads a channel no player has gives `input: the game reads Wii controller N (KPAD), and no player is a Wii controller there` (one line a channel); (2) `input: player 2: Wiimote (no extension) on DualSense 2 …`, the game sees the D-pad the right way round when the DualSense is held normally; (3) the D-pad rows read up Up, down Down, left Left, right Right after Nunchuck on (Left, Right, Down, Up before it); `input: player 2: Wiimote with Nunchuck on …`; the game sees the stick, C (L1) and Z (L2); the pointer follows the finger and goes when it is lifted; (4) `Wiimote with MotionPlus, Nunchuck` and the game sees the turn; (5) Controller 3's Right goes from Disabled to Wii U Pro Controller (no third GamePad). By FTP: `config/controllerProfiles/controller1.xml` holds `<type>Wiimote</type>` and `<device_type>` (Cemu's numbers: 2 Nunchuck, 5 MotionPlus, 7 both) |
| 5.10 | Input | merged into §5.9 (M7) | — |
| 5.11 | Save/load | Save in-game, quit, relaunch, load | save present in `mlc01/usr/save/...`; loads; file modes 0666/0777 |
| 5.12 | Updates / DLC | Base + update + DLC in game folders; then installed in MLC | update version shown in game; DLC content reachable |
| 5.13 | Stability | 2 h soak per title; ten boot→quit→boot cycles in one process; watchdog on | no crash or hang; direct/exec memory back to baseline ±64 MiB per cycle; exec growth logged |
| 5.14 | Performance | see §6 | — |
| 5.15 | Crash report: the guest's side | Copy the CPU test program built from this tree (`ps5/tests/guest/build.sh`, it has `crash=1`) to `/data/cemu/tests/cemu-guest-test.rpx`. (1) Settings › Debug › Guest Crash Test: Enabled; leave Settings; Quit; start the title from the home screen. The console closes the title. (2) Fetch `cemu-boot.log` by FTP. (3) Start the title again. (4) The same with CPU › Mode set to Multi-core recompiler, then Single-core interpreter. (5) After any real crash in a game, fetch the boot log at once | (1)–(2) `guest crash test: Debug > Guest Crash Test runs once: turned off and saved`, `cpu test: Debug > Guest Crash Test: the program reads a null pointer's field …`, `cemu: [OSConsole] cemu-guest-test: crash reading a field at offset 0x18 through a null pointer`, then `==== Cemu stopped: SIGSEGV (invalid memory access) ====` with `fault address 0x0000001000000018` (or the guest base + 0x18), the host registers and stack, then the `  guest:` lines as in §2.5: `PPC core 1, thread 0x… "crash test"`, `the fault is at guest address 0x00000018 … Cemu maps nothing below 0x00010000`, IP and LR as `cemu-guest-test + 0x…`, the registers with `r3 =00000000`, a backchain of at least three `cemu-guest-test + 0x…` frames, the thread list; `==== end of the report ====`. (3) the launcher shows, Guest Crash Test reads Disabled; (4) in the recompiler, `the host was in recompiled code: guest function 0x… = cemu-guest-test + 0x…` naming the reader (`powerpc-eabi-nm -S cemu-guest-test.elf`: `crash_read_field`); in the interpreter, `the recompiler is off (interpreter mode)` and IP inside `crash_read_field`; no hang: the title is closed within 10 s of the fault; (5) the game's `guest:` lines name the module and offset of IP and LR: compare them with the game's executable |
| 5.16 | The GamePad's screen, graphic packs, the In-Game Menu (M8) | The community patches come by themselves at the start (§5.24). (1) Play a game that draws a picture on the GamePad (one that shows a map or the same picture on both screens); in game, Options › Screen; play 2 minutes; Screen again. Then a game that draws nothing on the GamePad, the same. (2) Settings › Graphics › Download latest community patches: answer Yes. Then again (no update). (3) Square on a game › Community Patches: turn on its 60 FPS pack (Mods, "FPS++" or "60FPS" by name) and set its FPS limit to 60, and turn on its resolution pack at 2560x1440; Play 5 minutes. (4) In game, Options › Community patches: change the resolution preset (a restart message), then More › Restart Game. (5) In game: More › Overlay › Position Top left, FPS on; Resume, 1 minute. More › Audio: TV Volume 30%; Resume. (6) Options › Screenshot; then fetch `/data/cemu/screenshots/` by FTP. (7) More › Save Boot Log, then fetch `cemu-boot.log` while the game is still paused. (8) Triangle: hide Edit game profile, move Overlay down, Triangle; Return to Library, Play again, Options. (9) More › Edit game profile › Mode one step; Circle; Restart Game | (1) `screen: the TV shows the TV's screen at the start`, `screen: the game sent its first GamePad picture (854x480) …`, at Screen `screen: the GamePad's screen (N pictures so far, the last 854x480)`; the TV never goes black while the GamePad's screen is shown; each minute `screen: the TV shows the GamePad's screen; in the last 60 s the game sent … TV and … GamePad pictures; the last picture was kept for … frames`; for the game with no GamePad picture: `screen: the game has sent no GamePad picture yet: the TV's picture stays`; (2) `gfxpack: download: …` lines ending in the release's name and `… installed`, `gfxpack: loaded again (…): N packs`; the second time Cemu's "No updates available."; (3) at Play `gfxpack: active: …` for each pack with its presets, `gfxpack: N packs for this game, 2 active`, `gfxpack: a graphic pack sets the vsync to 120 Hz; the game is paced at 119.88 pictures a second`, `gfxpack: the TV picture is 1280x720, rendered at 2560x1440 (a graphic pack's resolution)` (or the game's own size); the game's own frame rate shown by the overlay or the 60 s lines near 60 (a game that cannot hold it at 1440p goes in §6 and RISKS R45); (4) `menu: graphic pack … (after a restart)`, `menu: Restart Game: the title is shut down and started again`, `game: game N of this session (Restart Game)`, and the next `gfxpack: the TV picture is …` at the preset's size; (5) Cemu's overlay at the top left with the FPS; `menu: Cemu's settings saved (overlay Top left at 100%; volume TV 30%, …)`, the TV's sound lower; (6) `menu: Screenshot: TV picture N goes to …/screenshots/Screenshot_….png` and `game: TV picture N (WxH) written to …`; the PNG is the game's picture without the menu; (7) the fetched log ends with `menu: Save Boot Log`; (8) `menu: More shows audio,overlay,…` and More in that order after Play; (9) `menu: the game profile of … was saved (gameProfiles/….ini)`, and after the restart `cemu: gameprofile path: …` names the config folder's file |
| 5.17 | The In-Game Menu keeps its buttons from the game | In a game where Circle, Cross and the d-pad act at once (a menu or a jump): (1) open the In-Game Menu with Options; move through the tiles with the d-pad and the left stick, press Cross on Screen twice, push R2; (2) close it with Circle and keep Circle held 2 s, then let go; (3) open it again and close it with Options held 2 s; (4) open it again, choose Resume with Cross and keep Cross held 2 s; (5) set Settings › General › In-Game Menu Button to Hold Options and hold L1 and R1 when that opens nothing, as before; (6) open the menu with the console's PS button and come back; (7) where a game shows its software keyboard, type a word, then Done | (1) the game shows no reaction to anything pressed while the menu is open (no jump, no cursor move, no rumble); (2)–(4) nothing happens in the game when the menu closes or while the closing button is held; the game reacts to the next press after it is let go; the boot log has `input: the In-Game Menu closed; the game gets the pad again once every button is let go (1 pad(s) to let go)` and, once it is let go, `input: player 1: every button is let go; the game has the pad again`, once per close; a gyro cursor does not jump after the close; (5) Hold Options behaves as before (a short press is the GamePad's +); (6) `game: the console's menu is over the game; the in-game menu is open`; (7) the keyboard types as before and the game gets the word |
| 5.18 | The logo | (1) Look at the title's tile on the home screen; (2) start the title and watch the launcher's header 20 s; (3) Settings › General › Animated Logo: Disabled, then leave Settings and watch 10 s; Enabled again; (4) start a game, return to the library | (1) the tile shows the square logo: dark, one blue outline, "Cemu" over "PS5" in white; (2) the header shows the same logo with "by Press5elect" beside it and a soft blue glow that rises and falls about every 4 s; the launcher stays smooth at its refresh rate; (3) disabled: the glow is steady; (4) the header's logo goes on from where it was |
| 5.19 | Draws skipped while a pipeline compiles (the black characters) | With Settings › Graphics › Async shader compile at its default (Enabled), play the game whose characters were black for 5 minutes from a fresh start, then Return to Library; fetch `cemu-boot.log` (More › Save Boot Log first). Then play it again (the shaders now in RADV's cache), and once with Async shader compile Disabled | the characters are drawn in colour; the boot log has up to 20 `[pipeline] draw N skipped while its pipeline compiles: target WxH, …` lines (none for targets up to 256x256, cube maps, texture arrays, 3D targets, stream-out or an occlusion query) and `[pipeline] the title ended: N draw(s) skipped while their pipeline compiled (async shader compile on)`; the second run skips fewer draws than the first; with it Disabled the count is 0 |
| 5.20 | Capture Frame (the black characters) | (1) Play the game to a place where a character is black and stands still, near the camera. Turn the camera until the character's body covers the exact middle of the TV; the larger it is, the better. (2) Options › More › Capture Frame (when More does not show it: Triangle, Cross on Capture Frame, Triangle). Do not touch the pad: the picture stops for some seconds, at most about two minutes. (3) Wait for the sentence at the top of the screen, "Frame captured: … It is in …". (4) Options › More › Save Boot Log. (5) Fetch the folder `/data/cemu/dump/captures/1` (its two files) and `cemu-boot.log` by FTP, then delete the folder on the console. (6) On the PC: `ps5/tools/read-capture.py 1`, then `ps5/tools/read-capture.py 1 --replay touching --point 4` | (3) the game goes on as before after the sentence; (4) `menu: Capture Frame: the next whole frame goes to …`, `[capture] started: …`, `[capture] done: N draws (0 not drawn), N changed a probe point, … 0 uniform ranges the GPU read otherwise than written, …`, `[capture] N bytes in …` (below 252 MB); any `[capture] left out: …` line says what is missing; (6) the history names the draw that makes the centre black with its inputs' flags, and the replay says of it "the same" (an input is wrong) or "DIFFERS" (the driver side). `--export FOLDER` writes the frame's picture: with the character in colour there, the fault is one of synchronization |
| 5.21 | The black characters fixed; Return to Library | (1) Play the game whose characters were black, to the same place; look at every character near and far, and at glow around them. (2) Options › Return to Library with Cross, once with a short press and once holding Cross until the library shows, then let go. (3) Press Cross on the game | (1) The characters have their colours. (2) The library stays, both times; the boot log has no `ended by Play` right after `the launcher is shown again`. (3) The game starts |
| 5.22 | Shaders used again at the next start | Settings › Debug: Shader Dump Disabled, Graphics Driver Test None. Play one game 5 minutes, Return to Library, quit. Start the title again, play the same game over the same places, quit; save both boot logs | The second log's `[cache] the title's start` line has 0 shaders compiled and 0 pipelines compiled, and its `new in the last 60 s` lines few compiled |
| 5.23 | The data folder | A USB drive (exFAT) plugged in, the existing installation kept. (1) Start: the question comes; choose Console Storage. (2) Play a game, save, Return to Library. Settings › Folders › Data Folder › USB Drive 1 › Move the Data There; Cancel half-way; the same again to its end. (3) Play the same game. (4) Quit, move the drive to another port, start. (5) Quit, unplug it, start: Continue Without It; quit; plug it in, start. (6) Move back to Console Storage. Save each boot log | (1) Nothing is moved, the library as before. (2) Cancelled: the data still used from the console; then "Cemu keeps its data in ..." and no `mlc01` left in `/data/cemu`. (3) The save is there; the `[cache]` lines show its shaders from the cache. (4) `data:` says the other port. (5) The page says the folder is not there; the drive's data is back at the next start. (6) As (2). No crash; the copy's MB and seconds are in the `data:` lines |
| 5.24 | The community patches by themselves | (1) With packs downloaded before: start with the network on, wait a minute on Home. (2) By FTP rename `graphicPacks/downloadedGraphicPacks/version.txt`'s text to an older name, start. (3) Delete `downloadedGraphicPacks`, start, and Play a game while it downloads; Return to Library. (4) Start with the network off | (1) No message; `gfxpack: download:` names the same release and downloads nothing. (2) "The community patches were updated."; the packs that were on still are. (3) The game starts at once; back in the library the download runs again and ends. (4) No message, the reason in the boot log |
| 5.25 | A game's own settings | (1) Square on a game › Game Settings: TV: Volume 20%, Own Controllers on, its Input settings with another controller for player 1; Back; play it, then another game. (2) In the first game: More › Audio, Volume 40%; Return to Library; look at Settings › Audio. (3) In the game: More › Game Settings, Triangle on TV: Volume, then Mode to Single-core recompiler, Restart Game. (4) Square twice, Return to Library, play it again. Save the boot log | (1) Only the first game is quiet and has the other controller; `game settings:` names both. (2) The game's is 40%, Settings is as it was. (3) The volume follows at once; after the restart `cemu: CPU-Mode: Single-core recompiler`. (4) `game settings: nothing of the game's own` |
| 5.26 | The CPU test after the multiply-add fix | Debug › CPU Test Program, start; `compare.py expected/pc-recompiler.txt cemu-boot.log` | `compare: 87 of 87 the same` |
| 5.27 | The text over the game | In a game: More › Overlay, Position Top left, FPS on; Resume. Look at it from the sofa, also while the first shaders are compiled | The text is easy to read and inside the picture; the notifications at the same size |
| 5.28 | Both screens on the TV | In a game that draws its GamePad screen: More › Screen Layout, each layout in turn, Resume each time; then the Screen tile; then Picture in Picture with a finger moving over the touch pad, and a button of the game on the GamePad's screen touched. Compare the FPS overlay with One Screen. Save the boot log | Both screens in their shape, no flicker, the menu and the overlay over both. The Screen tile makes them change places. The ring is under the finger and the game reacts where it is. The same frame rate as with One Screen. `screen: the TV shows both screens` in the log |
| 5.29 | Shader caches from the collection | A game the collection has, its cache small at first (a few MB). Square, Shader Caches: note the counts, Download shader caches, Yes. Then Play, and once more after Return to Library. Then the same with a game whose download is 20 MB or more. Save the boot log each time | The counts grow by what the page said was added. The first start shows Cemu's loading screen with the new count, the second is much shorter. `shadercache: download: installed` in the log, then `[cache] the title's start` with the compiled count and time, and `0 ... compiled` on the second start. On the second start the pipelines `from the driver's cache` take a few ms each at most (not tens, and no `longest` of seconds), and `driver: shader cache` says how many MB there are. `driver: compile threads: ... at a game's start 12 for each` and `heap: threads share 32 arenas` are in the log. No `memory` line close to its limit with the large one |
| 5.30 | Performance baseline (M9) | Three games: one that runs well, one that runs slowly, one with heavy scenes. Settings at their defaults, the same community patches each time. Play each once first, so its shaders are cached. Then, for each game, three times: Play, load the same save, stand in the same place for three minutes without opening the menu, open the In-Game Menu, Return to Library. Save the boot log after each game | Each run's boot log has at least three pairs of `perf:` lines. The middle minute's values are the baseline; the difference between the three runs is the spread a later change must beat |
| 5.31 | Account, controller profiles, second controller | Two DualSenses. (1) Settings › General › Active account › Mii name: type a name. Play a game that shows it, Return to Library, change it again, play the same game. (2) Mii: give a `.ffsd` file from a USB drive, play a game that shows Miis. (3) Settings › Controls › Input settings › Controller 1: Second Controller: DualSense 2; map A to a button of the second. Play. (4) Profile › Save As, then set the Second Controller to Disabled, then load the profile. Restart Cemu and look again. Save the boot log | (1) The new name each time, without restarting Cemu. (2) The Mii's name; note whether its face is drawn. (3) A only from the second controller, everything else from the first. (4) The second controller and its A are back, and still there after the restart. `account:` and `input: player 1: second controller` in the log |
| 5.32 | A title that needs the Mii files | Turn its community patch for the crash off, no Mii files supplied. Start it and go past the title screen | No crash. The boot log has `Mii files: missing, so the title's Mii check at ... is skipped`. With the four files copied in (Settings, Folders, System Files) and the patch still off: `Mii files: all four are there`, and no crash |
| 5.33 | Writing behind the game's back | Debug, Boot Log: Always. Play a game that compiles new shaders for ten minutes, Return to Library, play it again, Return to Library, close Cemu. Save the boot log after each game | No hitch of about a second, and no freeze at Return to Library. `write helper: started` once in the log, with no `stopped answering`; at the end `write helper:` with its MB, and 0 failures. `GPU thread: exit:` lines add up to a few seconds at most. In the `perf:` lines the longest picture is a pipeline's, not 0.9 to 1 s again and again. The second start compiles next to nothing. Once more without a payload loader: `not started`, and still no freeze |
| 5.34 | Stored pipelines, core layout, profiler | Debug, CPU Profiler: Enabled. A game that hitched on shaders: play the same five minutes, Return to Library, play them again, Return to Library. Save the boot log. Then set CPU Profiler to Disabled and play once more | `cpu: the GPU thread has a core of its own (processors 0xc0)` and `0x1f00`, neither `NOT SET`. In `[cache] the pipelines the game asked for:` nothing under the rectangle shader or other state; note the number by the vertex offsets. The second time next to nothing is compiled in the game. `profile:` lines for the GPU thread and the three cores every 30 s, with functions by name. Without the profiler, fewer hitches than the build before; `perf: what made the late pictures late:` says what is left |
| 5.35 | Caches before the start, second game, Use Update | (1) A game whose shader caches were never downloaded: Play. Return to Library, Play again. Close Cemu, start it, Play again. (2) Another such game: Circle while it downloads. (3) Two games after each other, the second the one that crashed. (4) The game with the black screen: Play; then Game Settings, Use Update: Enabled, Play | (1) The first time a bar, then the game. The second time nothing is looked for; after the restart it is looked up and not downloaded. (2) The game starts at once. (3) No crash. (4) It goes past its logos without the update; with it, the boot log has the report on a title that waits |
| 5.36 | Home | (1) Start Cemu on a console with settings from an older build. Move over the games, to the second page, down to the dock, open each of its buttons and come back. (2) Choose a game that supports only the GamePad, one with the Pro Controller, and one with Own Controllers set to the other. (3) General, Theme: Blue, restart Cemu | (1) The White theme, or Dark if Wii U Menu Dark was chosen. (2) The corner's controller follows the game. (3) Blue, also after the restart, in the In-Game Menu too |
| 5.37 | Upscale filter FSR1; the glow above 720p | (1) A game without a Resolution patch, at Display Resolution 2160p: a still place with Upscale filter Hermite, then FSR1 (Settings › Graphics, or Game Settings). Show FPS on. (2) The game whose glow was wrong, its Resolution patch at 3840x2160, at the same place | (1) Edges are cleaner and sharper with FSR1, no halos, `Upscale filter: FSR1` in the boot log; note the frame rate of both. (2) The glow is smooth, as at 1280x720; the boot log says `the glow stays at the game's own size (2 rules left out)` |
| 5.38 | A start at 120 Hz | Boot Log: Always, Refresh Rate: 120 Hz. Start and quit Cemu ten times. If the console goes down, start it again and fetch `cemu-boot.log` before starting Cemu, or `cemu-boot.previous.log` after | Each log has `display: opening the TV's output and switching it to 120 Hz`, then `the TV's output is open` about 2 s later. After a crash the last line tells which side of the switch it was |
| 5.39 | Games one after another | Boot Log: Always. Play three games in a row, a few minutes each, going back with Return to Library in the middle of play; make at least one of them a title that froze as the second game | Each game shows pictures and keeps running. After each, `GPU thread: exit:` lines; `left unfinished by the game and dropped:` where the game left something. No `no new picture for 20 s` |
| 5.40 | The same game twice, settings changed between | Boot Log: Always, the overlay on. A game with an FPS patch and a resolution patch: play 3 minutes, Return to Library, play again 3 minutes; then choose another resolution in Community Patches and play again; then Restart Game from the In-Game Menu. While playing, change Upscale filter in Game Settings | The same speed the second time. `Applying patch group` and `Activate graphic pack: ... [Presets: ...]` at each start, `rendered at` the resolution chosen. The filter changes in the picture at once |
| 5.41 | A stutter once a second | As 5.40 | `perf:` p99 near p95; no late picture a second put down to the GPU thread's own work. `game: the heap after the game:` after each game: the part in use should not grow from game to game |
| 5.42 | The themes on every screen | General > Theme: White, Dark, then two of the colors; open every screen, the In-Game Menu and a keyboard | The same glass, frames and buttons everywhere; all text readable |
| 5.43 | Phone GamePad | Boot Log: Always, the overlay's FPS on. A game that draws its GamePad screen. (1) Play 3 minutes without a phone. (2) More › Phone GamePad: Cross, scan the code, Resume, play 3 minutes and touch things on the phone; lock the phone and unlock it. (3) The same game from a network share, without and then with the phone, 3 minutes each. (4) Make a New Key: the phone is let go. Save the boot log | The game's screen on the phone, touches where the finger is, the DualSense as before. The same frame rate in all four parts: compare the `perf:` lines. `phone:` near 60 (or the game's own rate) pictures a second, shown after 30 ms or less on a good Wi-Fi; no `late` that the lines without a phone do not have |
| 5.44 | Threaded recording | Boot Log: Always; Debug, CPU Profiler: Enabled. A demanding place in a large game, the camera still: 3 minutes. Quit, set Debug, Graphics Driver Test: No Threaded Recording, start Cemu again, the same place 3 minutes. | The same picture both times. `driver: threaded recording on` and `off`; the pictures a second and the GPU thread's busy share of both runs go in HISTORY. |
| 5.45 | A game started from the Wii U Menu | With the system software in `mlc01`: start the Wii U Menu from the library, start a game in it, play a minute, Return to Library. | The game starts; the log has `game: ended (it starts another title)` and then `started by the title before it`; Return to Library works. |
| 5.46 | The console's profile again | Boot Log: Always; Debug, CPU Profiler: Enabled. The same game and place as the run of 2026-12-24, 3 minutes at 1920x1080 and 3 at 3840x2160. | More than 57.97 and 52.09 pictures a second. `radv_ps5_submit` is under "driver submit", not under "GPU thread"; `__OSLockScheduler` is well under 10 % of core 2. No sound underruns, no new hitches. |
| 5.47 | Compressed depth buffers | Boot Log: Always. The game and place of the 4K run of 2026-12-25, 3 minutes at 3840x2160. Then Debug, Graphics Driver Test: No Image Compression, start Cemu again, the same place 3 minutes. Then two other 3D games, 5 minutes each. | More than 54.20 pictures a second. Shadows, water, smoke and outlines look the same with and without compression. The `perf:` lines say how busy the GPU is; a `[depth]` line names each depth buffer that had to stay uncompressed. |
| 5.48 | Pipelines on the second start | Play a game for 5 minutes, Return to Library, play the same scene again. | No long shader loading at the first start after this update. The second time no "compiling pipelines" message in the scene; the log has `stored pipelines: N, and M with other vertex offsets`. |
| 5.49 | The shader-loading screen | Start a game with many stored shaders in two of the eight colors. | The game's picture and name, a moving bar, the frontend's color; no black pictures between it and the game beyond the game's own. |
| 5.50 | The start message | Start a game with two controllers set, one with a profile name of its own, in two of the eight colors | After the loading screen a card in the theme's look for five seconds: the player, each controller with its picture; the profile name only where one was given |
| 5.51 | Full sync at GX2DrawDone() | Boot Log: Always. A demanding game at 3840x2160, the camera still: two minutes with the option on, two with it off (More > Game Settings; it applies at once) | `[gpu] one picture's` has no wait at GX2DrawDone with it off, and more pictures a second. Look at brightness and glare as the scene changes: they may follow late |
| 5.52 | Games that use the libraries | Any game with echo or reverb; one with an on-screen keyboard or an error dialog | The log has no `Unsupported lib call` of the seven libraries |
| 5.50 | Compressed color buffers | Boot Log: Always. The place of the 4K run of 2026-12-25, 3 minutes at 3840x2160, then 3 minutes at 3200x1800 with FSR1. | More than 53.4 to 56.6 pictures a second at 4K, still 59.5 or more at 1800p, no wrong colors or blocks. The log has `[gpu] one picture` lines; `[color] ... uncompressed until its next clear or copy` names buffers that lose it for a while. If a picture is wrong: the same with Debug > Graphics Driver Test > No Image Compression. |
| 5.51 | The way into a game | Start a game with stored shaders, one without a boot picture, and one with Reduced motion on. | Starting fades in and out, the loading screen fades in, the picture grows to the whole screen and goes over into the game without a jump. Without a boot picture, and with Reduced motion, it fades only. |
| 5.52 | The first minutes of a game | Boot Log: Always. A game that took one to two minutes to reach its pace, twice, 3 minutes each. | It reaches its pace sooner than in build 9d11e729. The `[recompiler]` lines show few functions waiting after the first half minute. |
| 5.53 | Color buffers that return, and switches compiled once | Boot Log: Always. The place of the 4K run of 2026-12-25, 3 minutes at 3840x2160; then a game whose loading dropped to a few pictures a second. | No wrong colors or blocks. `[color] ... is compressed again` names the main buffers, and few of them leave the layout again; more than 50.4 to 54.7 pictures a second at 4K. The `[recompiler]` lines name no address twice and few with nearly the same bytes. |
| 5.54 | Library functions | Boot Log: Always. The game whose log named `AXFXReverbHiExpInit`, then two others, 3 minutes each. | Sounds in caves and halls have a reverb, and nothing crackles or is too loud. The log names few `Unsupported lib call` lines. `not applied` or `not drawn` lines name what a game asks for. |
| 5.55 | A game that stopped for good | Boot Log: Always. The game and the community patch of the run of 2026-12-26 that froze: play past the place, ten minutes. If it stops: wait ten seconds, then Return to Library. | It plays on. If a core was stuck: `==== Wii U core … in one time slice for 3 seconds` with where it was, and the game goes on after it; Return to Library comes back to the library within a few seconds, or the app closes with `the title cannot be ended` in the log |

## 6. Performance methodology

- **Metric:** the boot log's `perf:` lines (`diag/PerfStats.h`), written for every game, no setting: once a minute, when
  the In-Game Menu opens, and when the title ends. The time in the menu and the loading before the first picture do not count.
  - Pictures a second (the game's TV pictures), the slowest and fastest 6 s stretch, and the pace.
  - Between pictures: p50, p95, p99, the longest, and how many came later than 1.5 times the pace.
  - The GPU thread: how much of the time it is busy, and what it waits for: the game's commands, a fence the game writes,
    the GPU, the display, a pipeline made on that thread. A wait inside another counts once.
  - Submits a picture, how busy each Wii U core is, sound underruns, seconds spent slow.
  - `slow:` when the speed is under 95% for 2 s (at most one every 10 s), with the same breakdown for those seconds.
- **Speed** is the pictures a second against the pace the game holds: the display's pace divided by a whole number (59.94,
  29.97, 19.98, 14.99), the fastest held for 2 s in the last minute. Cemu's emulated clock follows the console's, so emulated
  time against console time (PSFlycast's metric) is always 100% here and says nothing.
  A drop from 60 to a steady 30 therefore reads as slow for a minute, then as the game's pace: read the pace too.
- **Method:**
  - Fixed scene per title, reached by a save.
  - Fixed settings recorded in the run record.
  - At least three runs per configuration, reporting median and spread.
  - Baseline first. One change at a time. Keep a change only if its gain exceeds the spread (PSGopher
    `docs/dev/performance.md`).
  - Cold-cache and warm-cache runs are reported separately. Performance claims use warm-cache runs, and
    cold-cache runs must show no stall beyond the async-compile skip.
- **Never:**
  - compare against a third party's numbers as if measured here;
  - publish a number without method and spread;
  - change an accuracy default for speed.

## 7. Regression runs

After every upstream merge, driver pin, SDK pin or frontend change, run the full battery:

- §5.3 startup;
- §5.4 capability dump;
- §5.6 cold-cache gate on T2/T3;
- §5.7 boot of T1–T10;
- §5.8 rendering for the titles touched by the change;
- §5.13 multi-title cycle.

Results go in `HISTORY.md`.

## 8. Test title list (codes; mapping kept locally)

Chosen to cover subsystems, not popularity. The concrete titles are an owner choice, from games the owner
legally owns.

| Code | Purpose |
|---|---|
| T0 | Open-source homebrew RPX test programs built by me (CPU, FP, threads, timers, input, audio) |
| T1 | A 2D title (simple boot, AX audio) |
| T2 | A large open-world first-party title (heavy pipelines, streamout, long sessions, code cache growth) |
| T3 | A title known to use geometry shaders/RECTS |
| T4 | A GamePad-primary / touch-driven title |
| T5 | A gyro-aim title |
| T6 | A title using texture readback / `GX2DrawDone` heavily |
| T7 | A video-heavy title (H.264 cutscenes) |
| T8 | A title shipped as WUD/WUX (keys path) and one as NUS (ticket path) |
| T9 | A title with an update and DLC |
| T10 | A title with a known upstream per-title workaround (game profile), to check profiles apply |

## 9. Capability status (2026-12-21)

| Capability | Status |
|---|---|
| PS5 CMake mode, toolchain, deps cross-build | Build verified (2026-12-21; PC core libraries compile too, the PC executable not verified) |
| Packaging (eboot.bin, sce_sys, notices, ZIP) | Build verified for the title folder (signed eboot.bin, param.json, placeholder icon, libc.prx, notices, release check); ZIP not implemented |
| Start-up, splash, shell exit | Build verified (not run) |
| Boot log + crash reporter | Build verified (not run) |
| MXCSR policy | Build verified (IEEE at `_start`, threads inherit through the platform layer; a guest core sets FTZ and clears DAZ, as on the PC, unless Debug > Denormals Are Zero; not run) |
| MemMapperPS5 (guest memory, jump table, exec) | Runtime verified on PC only (`GuestMapper` against the mock platform layer, which places ranges as the layer does; address space given back is used again, the heap's range kept clear); build verified for the PS5 (not run) |
| FiberPS5 | Runtime verified on PC only (`fiber_test`: 10⁶ switches, MXCSR/x87 CW, callee-saved registers); build verified for the PS5 (not run) |
| TSC clock / PPCTimer / HighResolutionTimer | Runtime verified on PC only (the clock against stand-ins for the console's calls); build verified for the PS5 (not run) |
| Paths, data folder, permissions | Build verified (`/data/cemu` with `config/`, `mlc01/`, `games/`, `cache/`; umask 0; not run) |
| Write policy and accounting | Runtime verified on PC only for the classification and count; build verified for the PS5 (link wraps; not run) |
| Headless init (`CafeSystem::Initialize`, title list, save list), log sink, platform self-test | Build verified (not run); init order checked against upstream by `check-init-drift.py` |
| RADV build on PS5 Mesa's nightly line | Build verified for PS5_Mesa's public base `75238ae4db32` with `ps5/patches/PS5_Mesa` 0001–0037 (tree `879149365d23`, Mesa main `80b500ce9667` merged in) and PS5_Vulkan's base with `ps5/patches/PS5_Vulkan` 0001–0021 (tree `799ebcc4ddee`); the shader cache key is that of tree `9a05c4378726` (`ps5/patches/SHADER_BUILD_ID`); the archive's sha256 is `2fa27ea05499fcf89c2ddd115ca79f9939e5962f09be979e4c79d961baedfa89`, and it still exports `wsi_videoout_set_flip_rate` and calls the title's `ps5_title_videoout_vrr_unpeg` (weak), checked by tree, never by commit id: linked whole into the title; not run. Bug hunt 2: `build-radv.sh release` from a fresh checkout (Cemu-PS5 plus PS5_Vulkan and PS5_Mesa cloned from GitHub) builds the archive, and builds in two folders gave the same file (sha256 `54c2431e2d7f…`, the archive of bug hunt 2's older tree). M6's archive of tree `bd32bd43a668` has sha256 `0e3e0a63663273ca…` (`.deps/radv-release/PROVENANCE.txt`); it was built once, and the two-folder rebuild was not repeated for it |
| Vulkan ICD loader + VK_KHR_display surface | Build verified (RADV's `vk_icdGetInstanceProcAddr`; surfaces at 2160p, 1440p, 1080p at 59.94 Hz, or 119.88 Hz with Graphics › Refresh Rate at 120 Hz, FIFO, a new surface on a mode change; not run) |
| Capability dump | Build verified (Debug › Capability Dump → `capabilities.txt`, written only when it changes; not run) |
| Launcher on Cemu's VulkanRenderer, pads, frame pacing log, display self-test | Build verified (not run); the PC preview still runs the same launcher code |
| Driver shader cache, compile-thread caps, driver pipeline cache policy | Build verified (`/data/cemu/cache/radv`, egid fixed at start, pipelines 3 and shaders 2 threads, Vulkan pipeline cache file not kept; not run) |
| Interpreter execution | Runtime verified on PC only (the guest test program on PC Cemu, §2.1); build verified for the PS5 (Debug › CPU Test Program runs it headless; not run) |
| x64 JIT with ABI thunks | Runtime verified on the PS5 in the multi-core mode (2026-12-22, build 1c0c888b: 83 of 87 results the PC's, the other four the interpreter's multiply-add, fixed since: HISTORY); before that on PC (`thunk_test`; the guest test program on `pc-ps5abi` identical to stock in both recompiler modes); the single-core mode not run |
| Thread layout / priorities | Implemented in part (core threads placed on processors 0–1, 2–3, 4–5; seen on the PS5 2026-12-22); priorities not implemented |
| IOSU/MLC/accounts/fonts start | Runtime verified on PC only (the headless driver: IOSU, `mlc01` made once, the default account, Cemu's shared fonts; §2.2); build verified for the PS5 (the boot log's `system:` block; not run) |
| Title formats (extracted, WUA, WUD/WUX, NUS), updates, DLC, saves | Runtime verified on PC only (the test titles, raw clusters, through Debug › Title Mount Test on the PC's driver; keys.txt never emptied; nothing rewritten on a second run); build verified for the PS5 (Debug › Title Mount Test; not run) |
| First game boot | Runtime verified on PC only for the graphics test program on Cemu's VulkanRenderer (both PC presets, lavapipe: pictures equal to the references, three games in one process, the GPU-thread error recovered, a first game ending on an error in a surface copy, stopped while its GPU thread starts, failing in its renderer or with a damaged executable, each followed by a game that draws; §2.3); build verified for the PS5 (Play, the In-Game Menu, Return to Library, Debug › Graphics Test Program; not run) |
| Capture Frame (one frame recorded draw by draw, replayed on the PC) | Runtime verified on PC only (`frame capture` in the host tests: pc-ps5abi on lavapipe, every value checked, every draw's replay the same, no validation message); not run on the console (§5.20) |
| Audio (TV; GamePad sound) | Runtime verified on PC only (the ring, the mix, the pause: `audio_test`); build verified for the PS5 (`PS5AudioAPI` on AudioOut, Settings › Audio; not run) |
| DualSense input, gyro, touch, rumble | Runtime verified on PC only (the maths: `input_test`; Cemu's input manager with a stand-in pad: `--input-test`; the Input settings in the preview); build verified for the PS5 (not run; the motion axes and the speaker port not seen on hardware) |
| GamePad swap mode | Runtime verified on PC only (`gfx`: the GamePad's screen on the TV, held, paused); the console showed it black before the held picture was fixed, and the fix has no console result yet (§5.16) |
| GamePad composite layouts, touch cursor | Runtime verified on PC only (`gfx` layout pictures at 1080, 1440 and 2160 lines on both PC presets; `screen layout`); not run on the console (§5.28) |
| Shader caches downloaded for a game | Runtime verified on PC only (`shader caches`, the preview, the collection's real archives opened by Cemu's `FileCache`); not run on the console (§5.29) |
| Caches and boot log written behind the game's back, the write helper | Runtime verified on PC only (`boot log`, `file cache`, Mesa's cache tests); the helper's payload builds and passes its ELF framing check; not run on the console (§5.33) |
| Performance measurement (`perf:`, `slow:`) | Runtime verified on PC only (`perf`, `gfx`); not run on the console (§5.30) |
| Account editing, named controller profiles, a second controller | Runtime verified on PC only (`input profile`, the preview); not run on the console (§5.31) |
| ImGui frontend: launcher main interface (F-M1: Home, Library, Settings > General, About) | Runtime verified on PC only (the software-rasterised preview, `ps5/tests/ui-preview`, made-up titles; 0 allocations in steady frames); build verified for the PS5 (linked; the boot's headless check not run) |
| ImGui frontend: CemuLibrary, launcher on Vulkan, game start, quick menu, keyboard | Build verified (CemuLibrary and the launcher on Vulkan from M3; game start from M6; the pausing In-Game Menu, the PS button's menu and the Wii U software keyboard from M7; not run); the pause runtime verified on PC only (`pause`, `gfx`), the screens in the preview |
| Launcher settings in Cemu style, Debug settings | Runtime verified on PC only (inventory test, preview); build verified for the PS5 (saved in `settings.xml` as a child of Cemu's config; not run). M5: Library › Saves, Settings › Account, Game Information › Contents (preview) |
| Network shares and USB drives (the virtual file layer, the elevation helper) | Runtime verified on PC only (the host `vfs` tests: VFS, shares, the ZArchive callback, the title scan over a virtual tree; `cemu-guest-host` links the SMB and NFS backends); build verified for the PS5 (cross-built; the elevation helper builds and passes its ELF framing check). Not run on a console (§5.5b): no share or USB drive has been read on hardware, and the elevation has not been granted |
| Data Folder (chosen at the first start, moved later); the community packs' check at the start | Runtime verified on PC only (`data folder`, the preview); build verified for the PS5 (not run, §5.23, §5.24) |
| Settings › Folders (game paths, MLC, shares, system files from any folder) | Runtime verified on PC only (the preview draws every page, the browser, the keyboard and the system-files page); build verified for the PS5 (`FolderServices` cross-built, not run) |
| In-process multi-title lifetime | Not implemented |
| FSR1 output filter (opt-in) | Not implemented |
| RTE (opt-in) | Not implemented |
| Performance options (scheduler set, guest-memory import, PGO) | Not implemented |

None is Hardware verified. Every Runtime verified entry is on PC only.
