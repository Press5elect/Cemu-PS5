# Cemu-PS5: history

Newest entry first. Every milestone, upstream merge, pin change and console run gets an entry.

## How to resume

1. Read `FEASIBILITY.md` §1 for the verdict, `ARCHITECTURE.md` §1–§2 for the shape, and `ROADMAP.md` for
   the current milestone and its acceptance criteria.
2. Check `OPEN-QUESTIONS.md` §A for answered and unanswered owner decisions.
3. Run `ps5/tools/bootstrap.sh` (is the machine ready) and `ps5/tools/check-sources.sh` (is every pin in
   `ps5/deps.lock` the newest), and take newer revisions before building. That means upstream Cemu `main`,
   PS5_PayloadSDK, PS5_Vulkan, PS5_Mesa, PS5_VulkanTemplate and the library releases. Then
   `ps5/tools/build.sh` makes `dist/PPSA99250/`.
4. Continue at the first unchecked task of the current milestone (the console acceptance of M2, M3 and
   M4, TESTING §5.1a, §5.1b with its 120 Hz step 6, and §5.5; then M5's §5.5a and §5.5b, M6's §5.8a, M7's §5.9,
   and §5.9a and §5.15, M8's §5.16, §5.28, §5.29, §5.23 to §5.27, and M9's §5.30, §5.31, §5.34 to §5.36). `ps5/tools/build-radv.sh check` first:
   the PS5_Vulkan checkout must be at the series' tree (bug hunt round 2).
5. After any console run, record the build identity, the command, the result and the TESTING §9 status change
   here.

## 2027-01-01 — The next version is 1.0.1, and a thread's processors in the SDK (not run on the console)

- **Version.** `ps5/VERSION` 1.0.1, `contentVersion` `01.000.001`. Test builds of the same day said 1.1.0. The console and the stores compare
  `contentVersion` alone, so `package.sh` now refuses one that is not `ps5/VERSION`'s.
- **SDK** (`patches/PS5_PayloadSDK/0005`, mine). A thread made with a stack below 2 MiB lost the processors its attributes named and ran on its
  creator's; and the thread that frees the stacks of detached threads could be held to one busy processor. Nothing in this title names
  processors in attributes (`KeepThreadOn` sets them from the thread itself), and the log's first thread starts the other one before any
  thread has a processor of its own. So no fault seen so far is explained by it: it is in for what is added later.
- **Tests.** The SDK's own tests over this port's five patches: passed. With the old `threads.c` the new ones fail, as they should.

## 2027-01-01 — Online play through Pretendo (PC-tested against a stand-in; not run on the console)

- **What is new.** An account can have Pretendo (or a custom service) as its Network Service. One folder is picked, and `otp.bin`,
  `seeprom.bin`, the 49 certificate files and a linked `account.dat` are found in it by name (FRONTEND, "Account"). They take effect
  without a restart.
- **Signing in with the ID and the password** (`frontend/OnlineSignIn.*`, `ACT_PS5SignIn`), in place of an `account.dat` from a Wii U. Three requests to
  the account server: the ID's number (`admin/mapped_ids`, which needs no login), the login with the hash a Wii U makes of the password, and the
  profile. What the server accepts was read in its published source; that the running one is the same is not known. No other site is asked.
- **Sockets.** `nsysnetPS5.inl` has every socket and lookup call games are known to use. `O_NONBLOCK` does not take on the console's
  sockets and FIONBIO does, so each one is made non-blocking that way, and a call that waits lets the other guest threads run.
  curl is built to do the same ("build 3"). Without an implementation, and answered as not supported: `getaddrinfo_async`,
  `getaddrinfo_async_rs`, `getaddrinfo_rs`, `dns_abort_by_hname`, `getsocklibopt`, `setsocklibopt`, `recvfrom_multi`, `simple_ping`,
  `simple_ping_result`, `get_nssl_rm_fd`, `get_socket_rm_fd`, `socket_lib_decode_error`: I found no description of them.
- **The friends service.** A packet that is not as expected no longer stops the title; a game can be closed during a sign-in; a sign-in the
  server refuses is over for the game too, which then goes on offline (it waited for ever).
- **Found by running the test often.** The local port of a friends connection was drawn from 0 to 10000 for a table of 10000, so one sign-in
  in about 10,000 ended the title (Cemu's code has this too). And a line break in a damaged `seeprom.bin`'s serial number split the sign-in's
  request in two; only its letters and digits are used now.
- **In a game.** While the title is online the In-Game Menu does not pause it. Save states stay refused while the network is in use.
- **Tests.** Sockets 60 checks in both modes; online (closed early, refused, signed in with an ID and a password, signed in with a friends list) in both modes; input 221, settings,
  libraries, loading, save states with pictures, UI preview. The last one needs llvmpipe held to AVX on a processor without AVX512-FP16: it makes
  such an instruction all the same. Not run: the full suite. Not known: how Pretendo's own servers and a real account behave.

## 2026-12-31 — The GamePad's picture is at full speed as soon as it is near again, and the tiles alone only on the GamePad (run on the console)

- **On the console (a5bd55d5, build d7d9422b).** With the GamePad far away (-81 dBm at the weakest) 53 pictures a second were sent; near again 60 (1905 in 32 s), and 60 in every report until the end, 7.6 minutes in all.
  The first key exchange was enough, so the new start of the adapter (the entry below) was not needed in this run.
- **The console's log (c03fd3a8).** After the GamePad had been out of reach it joined again at -72 dBm, and in the 40 s that followed at most 47 pictures a second were sent (16720 frames). The next connection, at -48 dBm on
  the same adapter, had the full rate. The picture's speed follows losses down to MCS 1 with 30 pictures a second when the signal is weak, and came back up one step at a time, 8 s and more for each, whatever the
  signal was by then. That this is what was seen follows from the counts; the log had no figures of the picture outside of games.
- **Now** a signal that has been too good for the step for a second ends it at once (`AirSpeed::Near`). The last step up is tried as before. The figures are in the log when a connection ends, and every minute in the menus.
- **The In-Game Menu** has its panels again, as before the change below. The tiles alone are the GamePad's: two rows over the whole screen, up and down between them. When the player takes the other controller the
  menu changes at once, and a finger that caused it chooses nothing.
- **Tests.** Session (memory, threads; new: far away and near again), host, input 221, settings, what a real GamePad is given around the menu, and the UI preview in both looks. Not run: the full suite.

## 2026-12-31 — Touch on the pages, an In-Game Menu of tiles, and a GamePad that connects after a failed start (PC-tested; not run on the console)

- **Touch.** A finger on the real GamePad's screen did nothing on the pages: only its buttons and sticks were passed on. Now a tap, a slide, and a finger that rests and carries a game work
  (FRONTEND, "Touch"), and the DualSense's touch pad does the same without a cursor. How fast pages turn while a game is held at the side follows from how near the edge it is.
- **The In-Game Menu** shows its tiles alone. The panel with what the game runs with is gone; More is behind Triangle, with every entry it had.
- **The console's logs (a132ae31).** The sharper picture is confirmed in numbers: QP 16 to 20 (28 to 35 before), about 60 pictures a second. In the session before it the GamePad joined eight times and
  the key exchange never got past message 3; the title started again, it connected at once. The cause is not known: message 2's proof was right each time, and the adapter not taking its beacon at
  first also happened in sessions that connected.
- **What is done about it.** After two such exchanges in a row the adapter is started anew, which is what helped. A message 2 with another number after message 3 begins the exchange anew instead of being
  ignored. The beacon is given to the adapter again every minute while nobody is there. The log now says which answers are not used and why, what comes unprotected, when the beacon was taken after all, and how
  long the network had been on when the GamePad came: a GamePad that did not connect after a long wait in the menu was reported, without a log of it.
- **Tests.** Link (memory, threads; new: an exchange that is never finished, one that begins anew), host (new: opened again at once), input 221, and the pages with a finger in the UI preview. Not run: the full suite.

## 2026-12-31 — A sharper picture on the real GamePad, its buttons on the pages, and the In-Game Menu on its screen (PC-tested; not run on the console)

- **The console's log (688eee51).** The fighting game's picture is smooth on the GamePad: 4017 pictures a minute, 11 requests, the biggest 21.5 KB. In a racing game the QP was 35 while the camera moved
  and stayed at 28 when it did not, with half the room unused: the soft picture that was reported.
- **Motion vectors.** The encoder looks for where each macroblock was (whole pixels, then halves and quarters, at most 70 by 55 pixels and inside the picture), so a moving camera no longer costs
  a whole picture each time. PC, the test's films, 20 KB at most: a moving world 34.4 to 37.3 dB with 9.7 KB instead of 17.9; a fast fight 27.7 to 33.6 dB.
- **What is left over goes into detail** (`SetFine`): while a predicted picture stays under 70% of its size, the QP goes down a step each picture, to 16. The moving world 44.0 dB, the fight 34.3 dB,
  a menu 48.7 dB. ffmpeg's decoder gives the same bytes as the encoder's own picture in every film.
- **Time.** 1.7 times as long (4.0 for 2.4 ms in the session test). `SetTime`: rows that take longer than their share of 8 ms are followed by a shorter search; with no time at all the fight has
  34.2 dB.
- **Buttons.** The pages, the In-Game Menu and the notes show A, B, X, Y, L, R, ZL, ZR, + and - from when a real GamePad connects until the first DualSense is used, and again when the GamePad is
  (`kit::ShowWiiUButtons`). Texts about the DualSense itself (the mapping, "Hold" at startup, the menu button) keep its buttons (`DUALSENSE_...` in ui/ButtonText.h). The drawings are my own
  (`make-wiiu-button-font.py`).
- **The In-Game Menu on the GamePad.** While it is up the GamePad shows the TV's screen with it, and after it the game's last picture for the GamePad, also when the game sends no new one (`MirrorMenu`).
- **Tests.** Encoder 167, session 312 to 317 (memory, undefined behaviour, threads), input 220, settings, loading screen, phone in a game, and new: what a real GamePad is given around the menu
  (run-gfx-test.py). The encoder is built without the thread checker in the session's test: it is one thread's, and seven times slower with it. Not run: the full suite.

## 2026-12-31 — The real GamePad's pictures are no bigger than a Wii U's, and a repair has time to help (PC-tested; not run on the console)

- **The console's log (a87f3c83).** Lights behind walls are gone: confirmed. In a fighting game the GamePad's picture went at 26 a second: 529 IDRs and 2015 requests in a minute, at -54 dBm and at the
  slowest speed. So it was not the signal, and the slower speed did not help.
- **Why it began.** Pictures of up to 60 KB were let through. A Wii U's predicted pictures are 18.5 KB at the 99th percentile and 24 KB at most, its IDRs 27 to 44 KB, and a GamePad loses the
  picture after one of 47 to 57 KB (measured by Cemu-GP). Here a predicted picture has no motion vectors, so a swinging camera makes every one as big as an IDR: 80 KB in the new test film.
- **Why it did not end.** The GamePad asks in every picture until it shows the IDR, two pictures after it came. The change below took a request 5 ms after an IDR for the loss of that one and sent
  another: nine a second, and the GamePad started over each time.
- **Now.** The encoder keeps to a size while it works (`SetMost`): 20 KB, an IDR 40 KB, less at a slower speed. Each macroblock row's QP (28 to 40) follows from what the rows took in the last picture and in
  this one. One pass, and half the time where pictures were too big (10.1 to 4.5 ms in that film). A picture that is a quarter too big all the same has an empty slot after it. An IDR has
  100 ms to help before the next one, then 200 and 400. The speed only goes down as far as the signal gives a reason to: one step above -65 dBm.
- **The log** also has the new pictures, those not ready in time, the biggest one and the QP.
- **Tests:** the encoder's films within a size, each decoded by ffmpeg to the byte; the session test asks as a GamePad does while it decodes, and when IDRs do not help.

## 2026-12-31 — Lights no longer shine through walls, and a real GamePad keeps its picture on a weak signal (PC-tested; not run on the console)

- **Lights through walls: the cause.** The change of 2026-12-27 (below) stopped a late answer to an occlusion query from landing in another query's memory. A title that draws a flare for
  every light asks how much of the light is seen, waits for the GPU's timestamp and reads the answer in the same picture. "Not there yet" is "seen" to it. On a Wii U the answer is there once the timestamp has
  passed; here the timestamp says only that the GPU thread has read the commands. A frame capture has all six lights behind walls, none of their boxes able to pass the depth test, and
  the flares of three of them in the picture. Before 2026-12-27 an old answer hid them by luck.
- **The fix.** `GX2QueryGetOcclusionResult` waits for the answer when the title itself has waited for a timestamp after the query's end: the case in which a Wii U has it. While it waits, the GPU
  thread hands over the command buffer with the query's end and looks for the answer after every draw. At most 6 ms in a picture; after three pictures in a row in vain, 0.5 ms for
  the next twenty. A title that only asks whether the answer is there is not held up. The `perf:` line counts answers that were not there when the title counted on them, and the time waited.
- **Nested queries counted too little.** What was drawn before a query inside another one was lost when its count came before the outer query's end. An error of Cemu's own; it adds it now.
- **On the PC:** `answers=1` in the graphics test, 900 reads after the timestamp: 0 answers before, 900 right after (with time enough for a driver that draws on the CPU).
- **The GamePad's picture.** A console log has a GamePad whose picture was gone for minutes while its input kept coming: it asked for a whole picture up to 71 times a minute. Video went at one
  fixed speed (MCS 6), each packet repeated at that speed only, and whole pictures are the biggest. Now (`AirSpeed.h`) two losses within three seconds make it slower (MCS 6, 4, 3, 2, 1), with more repeats and
  smaller pictures, 30 a second at the slowest; eight calm seconds make it faster by one step, longer after a try that failed. A whole picture that is too big is made again, coarser, before
  it goes. A request that comes after a whole picture was sent is taken for the loss of that one, and another follows at once. The log has the signal, the speed and the changes.
- **Tests:** the session test has a GamePad out of reach of the faster speeds: it finds the one that works by itself, has its picture, and goes back up. The link test has the slower speed on the air.

## 2026-12-31 — A real GamePad has its own input, and shows the frontend and the title's start (PC-tested; not run on the console)

- **Input:** while a real GamePad is there, the title's GamePad is that one alone: its buttons, sticks, touch screen, motion and rumble, where player 1's controller was added to them before. The
  DualSense that was the GamePad plays on as a Wii U Pro Controller of the last player who has none (player 4), as on a Wii U with both. Nothing of that is saved; five seconds without the
  GamePad, or the title's end, and the DualSense is the GamePad again. It is made only while the DualSense is at rest, as Cemu takes a controller's first state for its rest.
- **Buttons:** over a title only HOME opens the In-Game Menu; + is the title's. In the frontend + stays Options, and on the software keyboard Done. A button that closes a menu does not
  reach the title until it is let go.
- **Picture:** the frontend's screen is on the GamePad too, up to 60 times a second, made smaller in two steps (`CemuPS5PadCapture::Screen`). From a title's start until it draws on the GamePad
  itself, its own boot picture for it (`bootDrcTex`, else the TV's) fills the screen, while shaders and pipelines compile as well. A title without either has the loading screen there.
- **Tests:** `--input-test` has a stand-in for the GamePad (20 checks); `run-loading-test.py` has what the GamePad is given, at a first and a second start. The link test waits for the frame it
  counts, which it read too early now and then.

## 2026-12-31 — No standstill while a title's stored pipelines compile (PC-tested; not run on the console)

- **Console, build 4e6727cd:** the first real GamePad was paired, came back by itself after a restart, and ran a title for 76 s: 6999 pictures at 1.68 ms each, 21231 input packets. A title
  with 15822 stored pipelines, 5499 of which had to be compiled anew, then stood still in both runs, once for 94 s. Every thread did, the GamePad's too, so it dropped out.
- **Why:** 12 threads compile at a start, at priority 700. They share spin locks and allocate while they hold one. The recompiler works ahead of the title at the same time, on two threads at
  720. When one of those had a lock of the heap, the holder of the spin lock waited for it, the others spun without ever sleeping, and the console, which gives a processor to the better
  priority strictly, left the one all of them waited for without one. The log has it: a function of 4 bytes took 110960 ms, and the longest had 15 ms of work. It needs a start that
  compiles thousands of pipelines, which no console run had since the recompiler works ahead.
- **Fixed:** who waits for `FSpinlock` sleeps for 50 microseconds after 1000 looks. The start's compile threads run at 720, beside the recompiler's, behind the loading screen, controllers and
  log. The real GamePad's radio, link and sending threads run at 690.
- **Proof:** `spinlock_priority_test` (strict priorities on the PC, more compile threads than processors): with the old lock nothing moves any more within seconds, in three runs of three;
  with the new one it never stops. That the console's standstill was this one is what its log says, not yet a run.

## 2026-12-31 — Streamed textures keep their newest data; the game's vsync does not wait for the display (PC-tested; not run on the console)

- **Textures, why:** a title that streams its textures moves the levels it keeps to new memory with GPU copies, while the CPU puts a larger level there from the disc. Memory is used again and
  again. Cemu knows for a texture as a whole whether the GPU changed it, so an old GPU copy came back over newer data from the CPU, for good, and a new base level had the others loaded from
  memory that only the GPU's copy of them is right about. On the console a floor was lit in rainbow colors: from the shaders of the captured frame, another texture's picture in its light map's
  place (the light map itself is not in the capture).
- **Fixed:** each level of a texture of one layer has a sum of 64 values of its memory as it was when the level was loaded or copied (`LatteTC_ps5Note`). Before one texture's level is copied to
  another, and before a load, the sum says whether the CPU wrote there since: then that level comes from memory, and only that one. Levels that were drawn have no sum and stay as they were.
- **Proof:** `gfx: moved textures` (five orders of copies and writes, two levels each): three wrong cells before, none now. Cemu's own way of loading had the same three, so it is not the
  loader of many layers.
- **Vsync, why:** the GPU thread waits for the display for 12 of a picture's 16.7 ms at full speed, and the game's vsync came from that thread, so only after the wait. Pictures were even on the
  TV, but a title that moves things by the time it measures between them took uneven steps.
- **Fixed:** the wait for a free image looks every 0.2 ms, and the vsync goes on in it (`LatteTiming_ps5VsyncWhileWaiting`).
- **Measured on the PC** with a display of 59.94 Hz made up by the test host (`CEMU_TEST_DISPLAY`), 720 pictures: the vsync late by 12.2 ms before and 0.2 ms now (half of them), 27.2 and 8.4 ms (99%);
  steps more than 2 ms off: 42 and 18 of 659. `gfx: even time` checks the delay.
- **How far it goes:** how even the steps are depends on how the two clocks stand: three more runs each gave 40, 4 and 26 steps off before, 19, 13 and 17 now. The jumps of 30 ms and more are
  gone. A title that was reported to be uneven at 60 pictures a second may have another reason.
- **Log:** "perf: the game's own time between its pictures ...; its vsync came late by ...", the game's swap interval, what it waits for in a picture, and 32 times in a row on both sides.

## 2026-12-31 — One title's soft shadows no longer have spots and stripes above 720p (PC-tested; not run on the console)

- **Why:** with that title's Resolution patch, the soft shadows where things touch (under boots, in corners) were spots and stripes. The title turns the shadow's samples with a pattern of 4x4
  pixels and then takes the mean of 4x4 pixels, which removes just that pattern. The patch enlarges the shadow picture, so the pattern grows, and its own shader divides the mean's steps by the
  same factor: at 3840x2160 it covers a ninth of the pattern.
- **Fixed:** that shadow picture stays at the title's own size, with the title's own shader (`GraphicPack2::ps5LeaveOutBrokenRules`, which did the same for the glow). The rest is still drawn at
  the patch's size. The boot log says "the soft shadows stay at the game's own size".
- **Proof:** two frames captured on the console. The title's shaders, worked out on the PC from the captured depth and constants, give the console's shadow picture (mean difference 0.00004 of 1; the
  patch's mean within 0.001). What is left of the 4x4 pattern: 0.0012 and 0.0013 with the patch's shader, 0.0002 at the title's own size. Enlarged with the title's own shader it is 0.0003, but
  with fine lines at edges, so the title's own size it is. The other small pictures of those frames (glow, depth of field) are right.

## 2026-12-31 — Textures of many layers are loaded at once (PC-tested; not run on the console)

- **Why:** a console log of the first seconds of a game had pictures of 35 to 154 ms whose time went into texture data: 913 to 4408 slices in one picture, 18 to 28 µs each. The GPU
  thread untiled each layer of each level alone, into memory it cleared first, copied it to the upload memory, and had the GPU wait before and after each copy.
- **Changed:** `LatteTextureLoader_ps5LoadAll` reserves the upload memory for all of a texture, three helper threads (`cpu/Helpers.h`, on the processors for everything but the game and the
  GPU thread) and the GPU thread untile straight into it, and the GPU gets one barrier, one copy for each upload buffer, and one barrier. Blocks of 128 bits (BC2, BC3, BC5) have a fast path. The
  whole of a layered texture is hashed once, not once for each layer. A dump, or a replaced size or format, takes Cemu's own way.
- **The same pictures:** `gfx: textures of many layers` draws layers and levels of BC1, BC3, RGBA8, R8 and R5G6B5 arrays, a cube map and a 3D texture (its first layer), loaded both ways.
- **Measured on the PC** (RADV without a GPU, three runs each in turn, the GPU thread's time for texture data): two arrays of 80 layers of 1024x1024 with 11 levels, BC1 and BC5, 827 to 868 ms slice by
  slice, 281 to 284 ms at once; seven small textures, 334 to 372 ms and 134 to 154 ms.

## 2026-12-31 — A real Wii U GamePad through a USB Wi-Fi adapter (PC-tested; its first console run is in the newer entry on stored pipelines)

- **Added:** Cemu PS5 is the access point a GamePad pairs and connects with, through an adapter with an RTL8811AU or RTL8821AU. FRONTEND.md has what it does and where the code is.
- **Checked on the PC:** the adapter's driver against Linux's rtw88 on the same made-up chip (60 random boards, 162,829 writes: the same but for the differences meant); the access point against
  drc-hostap's own WPS and WPA2 client, and published vectors of CCMP, the key derivation and the key wrap; the pictures against ffmpeg's decoder, every pixel.
- **Only a console and a GamePad can show:** whether the adapter can be opened and starts, whether the GamePad takes the network and the pictures, the signs of its motion, range and delay.
- **Fixed in the tests:** "save states of a program that draws" could fail on a busy machine. Making a state lets the program go on for a millisecond when the GPU is not at rest in 100 ms, so the second state
  could be of a later moment. 48 runs under load: the 18 that differed had taken 7 to 23 tries, the 30 that were the same 2 to 4. Such a comparison is now made again; a difference at the same moment still fails.
- Tests: `gamepad_radio_test`, `gamepad_link_test`, `gamepad_session_test`, `gamepad_host_test` (address and thread sanitizers), `gamepad_encoder_test`.

## 2026-12-31 — The memory a game's world needs, made ahead of it (PC-tested; not run on the console)

- **Seen on the console (five of the owner's logs):** where a large game's world appears, 6 to 18 pictures are late, the longest 130 to 180 ms, with no shader and no pipeline compiled in that time. In the last long log the driver gets about 900 MiB of
  memory within 230 ms there, in blocks of 128 and 32 MiB about 10 ms apart, all on the GPU thread. Eight of the 32 MiB ones go back two seconds later, and seven are got again ten seconds after that, in the next dip.
- **The cost:** the console hands out memory as it was, so the driver clears each block, with `memset` and a flush of the whole range. `RADV_PS5_STREAM_ZERO` (PS5_Mesa 0015) leaves the same zeroes with stores past the caches: 7.3 ms instead of 19.4 for
  128 MiB on the PC's Xeon (best of 12). It was off; it is on now.
- **Changed:** a thread makes blocks ahead (`vulkan/MemoryReserve.h`): four of 128 MiB for textures, made again as they are taken, and seven upload buffers of 32 MiB, once. None is made with less than 3 GiB (1.5 GiB) of memory free, and they go back if
  memory runs out. Upload buffers up to 256 MiB are kept, not given back between two bursts.
- **New in the log:** each late picture has a line (`perf: late:`) with what it waited for, the GPU thread's own work and how much of that was memory, new textures and their data. About 80 ms of the longest picture are not explained by the memory: these lines are to say what they are.
- Tests: `memory_reserve_test.cpp` (address and thread sanitizers), `perf_stats_test.cpp`.

## 2026-12-30 — Fewer instructions for the same guest code, and shared cache lines in the scheduler (PC-tested; not run on the console)

- **Why:** in the owner's last long log of a game at 3840x2160 that does not hold 60, its heaviest place runs at 58 fps with the GPU 66 to 68% busy and one emulated core 99 to 100% busy, about 90% of that in the game's own recompiled code
  without a single function that stands out. What is left is to make the recompiled code itself cheaper.
- **Changed (recompiler, x86-64):** constants built by two instructions are one; values the translator only keeps for itself are no longer stored; copies between CPU registers that nothing needs are gone; the bits of a condition field are stored
  together instead of one by one; jumps within a function use their short form.
- **Measured on the PC:** the same functions of a real game's program, translated by the build before and by this one: 293423 to 267168 instructions in a sample of 12516 functions (-8.9%), and 22.1 to 21.0 MB of code (-5.1%). That is the
  size of the code, not a frame rate: the speed tests of calls, objects, matrices and copies do not differ by more than their own noise on the PC's Xeon. What it gives on the console is not known until it has run there.
- **Fixed (scheduler):** each emulated core writes a number of its own at every time slice, and it could be in one cache line with the others' and with a flag that every core reads. Where the linker put them decided it. They have lines
  of their own now, as have the fast mutexes' lock and the scheduler's flags. 40000 calls of OSYieldThread on the PC: 4.4 to 6.5 ms before, 0.9 to 1.4 ms with this change alone. Whether the console's build before had them in one line was not checked.
- Tests: the CPU test program's 87 results are the same in each CPU mode, with the PS5's calling convention too; loops, libraries, save states and the graphics scenes pass.
- States of builds before this one cannot be loaded, as with every build.

## 2026-12-30 — Pipelines that were compiled at every start, and save states of games that load modules (PC-tested; not run on the console)

- **Seen on the console (the owner's log):** a game compiled the same 91 pipelines at each start (3 s of work) and up to 26 of them once more while it was played; 87 draws were skipped for them, and parts of its picture were black.
- **The cause (`PS5_Mesa/0040`):** the console's GPU has no hardware path for most geometry shaders, so the driver runs them as compute, and it never put such a pipeline into its shader cache. That is every game with geometry shaders,
  and Cemu's own for the Wii U's rectangles (full-screen passes). They are cached now; the first start with this build still compiles them once. The rest of the shader cache stays as it is.
- **Changed:** with Async shader compile, a pass over a whole target that tests no depth is waited for and not skipped, in every game: what it draws may be drawn only once. Upstream has the rule for one game. Whether this was the
  black part of that picture is not proven: no capture shows it.
- **Seen on the console (the same log):** a state started from Home was refused: "the game has other modules of its own loaded in it". The game loads `erreula.rpl` while it runs, so at its first step it was not there. The state's modules
  are loaded to where they were now, and others released; a module's file that is missing or another one is named. The state test has two modules of its own that a thread loads and releases.
- States of builds before this one cannot be loaded (their format changed).

## 2026-12-30 — A texture format Cemu's Vulkan renderer lacked, and each controller's icon at a game's start (PC-tested; not run on the console)

- **Seen on the console (the owner's Capture Frame):** a character pure black below a straight line. Eight draws multiply the light by contact shadows read from a 128x1 table in `R16_G16_SNORM`, a format Cemu's Vulkan renderer did not know
  (its Metal renderer does): the log said "Unsupported color texture format 020f", the image got an undefined format number and read as zero. Of the 51494 pixels those draws' boxes cover, 51407 are exactly black in the capture.
- **Fixed:** that format and the eleven others with an exact Vulkan twin (the 8, 16 and 32-bit signed and unsigned integer ones, and 10-10-10-2 unsigned integer). A format still unknown gets a defined, cleared image and the same log line.
- Test: `signed=1` in the graphics test program, in `run-gfx-test.py`. The build before draws it black with validation errors, this one with the right colors and none.
- **Fixed:** the card shown as a game starts drew the Pro Controller for everything but the GamePad. The Classic Controller and the Wii Remote (pointed, sideways, with the Nunchuck) have their own icons.

## 2026-12-30 — No game on a share started with Search USB Drives off (PC-tested; not run on the console)

- **Seen on the console (the owner's log):** every game "did not load (status 2)", and every download ended after 1 ms with curl's "Out of memory". Search USB Drives was off for the first time in any log, so the title stayed in its
  sandbox as user 1. `network.cfg` is mode 0600 and was written outside the sandbox by user 0: it could not be read, and the log said "none yet". Why curl cannot start in the sandbox is not known: its error comes before any connection.
- **Fixed:** the sandbox is left whatever that setting says, as in every log of a working start; the setting only says whether the drives are searched for games. The two safety files still forbid it. A shares' file that is there but cannot be
  read is named with the reason, and a game on a share that cannot be read says so on the screen. New test: `elevation/sandbox_test.cpp`.

## 2026-12-29 — Save states from Home, a folder for them, and amiibo from files (PC-tested; not run on the console)

- **Seen on the console (the owner's log):** a save state started from Home was refused: "the game has another amount of memory in it". The game asks for part of its memory (the overlay arena) only while it runs, so at its first step it was
  not there. The state brings it now, and `/dev/ccr_nfc`, which games open later too. The state test has a thread that does both: 15 of its 59 checks fail on the old code, none on the new.
- **New: Save State Folder** (Settings > Folders): with Cemu's data, on the console, an M.2, extended or USB drive, or a network share. The states are copied, the setting follows, and only then the old copies go; on one drive they are renamed.
  A drive or share that is not there is said, and nothing is written elsewhere. States on a share are read on a thread. Tested with SMB, NFS 3 and NFS 4 servers.
- **New: Scan NFC tag/amiibo from file** (In-Game Menu, More), Cemu's own function with a page to pick the file, and Settings > Folders > NFC Tag Folder. A game's write replaces the file as a whole, so it works on shares and USB drives too.

## 2026-12-29 — v1.0.0 prepared, the first release

- **Version:** `ps5/VERSION` 1.0.0. The number 0.0.1 was only ever used for test builds, so the changelog starts with v1.0.0. Every release from here on gets its own number and its own changelog entry.
- **Pins:** libsmb2 0c773fceb737 (a server that goes away no longer raises SIGPIPE; replies that came before the connection's end are read; leaks in error replies; AES-128-GCM is offered first), libnfs f81044ae3ea5
  (names with a `/` from a server are refused; a leak), M PLUS 1 8db1ad86ad01. Everything else was the newest already, but for zlib, held at the RADV archive's. These two libraries have not run on the console yet.

## 2026-12-29 — The Remote's + and - on Home, and Circle held closes Cemu PS5 (PC-tested; not run on the console)

- **Seen on the console (the owner's video):** with the Wii Remote's hand on a game, + and - turned Home's page and it came back. While the pages slide, the games of the old page pass under the hand; it chose one, and Home went to that
  game's page. The next page's edge at the right did the same. Two checks of the preview fail on the old code and pass now.
- **Changed:** the hand chooses on the page that is shown only, and once it stands still. After a page is turned with a button, lists leave the hand out of it for 0.4 s as well.
- **Added:** Circle (a Remote's B) held for 0.7 s on Home asks whether to close Cemu PS5: Cross closes it, Circle does not. A short press goes to the dock and back, as before.

## 2026-12-29 — Vibration and MotionPlus of a real Wii Remote (PC-tested; not run on the console)

- **Console run of build f55b3d00 with a DolphinBar in mode 4:** the bar works: the Remote connects, its buttons and the sensor bar's cursor too (its reports are written as control requests, none was refused). It never vibrated, and its
  MotionPlus "does not answer (step 1)". 11 commands were answered and none after them; with an adapter (build ab11864c) it was 9, then none.
- **Cause:** two seconds after it connected the cursor asked for the MotionPlus: whether it is there (the 9th answer; the bar's own questions make it 11), then its calibration, 32 bytes at `0xA60020`. From then on this Remote takes no
  command: no answer, and its motor stays as it was, also when that was on. So neither the bar, the adapter nor the Realtek firmware is at fault. With a stand-in that goes deaf at this register the old code gives the
  console log's own numbers: 9 answered; 10 or 11, 20, 21 without an answer; "step 1"; no motor.
- **Changed:** Porpoise and libogc do not read that calibration, and Porpoise leaves the Remote alone while the MotionPlus is turned on. So here now: it is turned on right after it is found, asked for until it runs, and only then are the camera
  and the reports set for it; the same when it is turned off. The usual figures stand in for its calibration, and its rest is learnt as before.
- **If a Remote still stops answering:** after four commands without an answer the log says at which step, and its MotionPlus is not used again until Cemu starts anew: switched off and on, it vibrates.
- Whether the MotionPlus now runs on that Remote is for the console to show.

## 2026-12-29 — Mayflash's DolphinBar (PC-tested; not run on the console)

- **Console log of build ab11864c with a DolphinBar plugged in:** "no Bluetooth adapter (5 USB nodes)". Cemu knew Bluetooth adapters only, and did not say which devices it saw, so the log does not show the bar's mode.
- **Added:** `input/WiiRemoteBar.cpp`. In its fourth mode the bar pairs the Remotes itself and shows them as four HID interfaces of one device, `057e:0306`. As Dolphin's developers found, all four are there without a Remote, and only a write
  tells: an empty place is asked once a second, and a Remote has to answer. A bar in another mode (`0079:1803`) is named on the page.
- An adapter is taken first when both are plugged in. The log now names every USB device that is looked at.

## 2026-12-29 — A Realtek adapter's firmware is loaded at every start (PC-tested; not run on the console)

- **Console log of build ab11864c:** the Remote answered the first 9 commands (52 ms at most) and none of the next 21, while its buttons kept coming. So nothing that is sent to it arrives after its first half second: no motor, no camera, no
  MotionPlus. In the builds before, the motor stayed on for the same reason. When it was switched off it did not call again. The adapter had run its firmware since an earlier start in every log with this fault.
- **Changed:** Linux's btrtl never goes on with a firmware from an earlier run: it sends the chip back to its ROM, waits 200 ms and loads it anew, and it resets the chip at the end "to avoid firmware crash". Both are done here now
  (about a second at each start). Each Remote is also given a turn every 10 ms at least, as Dolphin asks for with other makers' adapters.
- **Not proven:** that the old firmware is the cause. The log now counts what was sent to a Remote, what it confirmed and how often it was held up, and names the chip's own failures and refused USB transfers.

## 2026-12-29 — A Wii Remote's camera and MotionPlus, and no more buzzing (PC-tested; not run on the console)

- **Console logs of builds 90eea20f and 3eaac26f:** the Remote buzzed all the time and the cursor went everywhere; no sensor bar was seen although one is there, and the MotionPlus did not answer. After a pairing by one of these
  two builds the Remote never called again (three chances in the logs: twice after it was switched off, once at the next start), after a pairing by 1769307c or an earlier build it did each time (3 of 3). The logs do not say whether a button
  was pressed in those three. The step by step log shows it needs 30 to 100 ms for an answer.
- **Removed:** the cursor that follows how the Remote is held. Each new tile gave a short buzz, the buzz shook the accelerometer, and that moved the cursor to the next tile. The queue of motor reports also held up everything else sent to the
  Remote. Whether the buzzing is why it did not call again is not proven: it is the only thing those builds did to a paired Remote that 1769307c did not. A buzz now comes at most every 150 ms.
- **Fixed:** Cemu sent the Remote a command every 25 ms without waiting for its answer. WiiBrew documents that the camera's state is then random, one of them taking no picture. Commands are now sent one at a time, each after the
  answer to the last (0.5 s at most), and the camera is set up in the Wii's own order, as Linux does it. With a made-up Remote that needs time for a command, the old code saw neither sensor bar nor MotionPlus.
- **Log:** how many commands were answered, refused or not answered, whether the camera has seen a light, and whether the adapter says it can be called.

## 2026-12-29 — A Wii Remote that calls, once more (PC-tested; not run on the console)

- **Console log of build 90eea20f:** the entry below did not fix it. After the restart the Remote called, was connected, never became ready, and the host hung up 8.2 s later. Switched off later, no call of it was logged.
  What the build did right: the adapter was ready at once, a Remote paired with SYNC gave its first report 55 ms after it was ready, and the cursor followed how it is held. Its MotionPlus did not answer.
- **Fixed:** a Remote that calls can open both its channels while its key is still being checked. The host looked at them only when a later message came, and none does: it waited, and hung up. Reproduced with the made-up Remote: 30 of 90
  orders of channels, key and news failed in this way, now none.
- **Fixed:** data that comes before the news of its link (they are two USB endpoints) is kept until then.
- **Back to the chip's own figures:** the 160 ms listening of the entry below. After a link's end the adapter is told again that it can be called, as Linux does.
- **Log:** every step of a connection with its time, and each call that is not answered, with the reason.

## 2026-12-29 — A Wii Remote that came back was deaf, and a pointer for every Remote (PC-tested; not run on the console)

- **Console log of build 1769307c:** the TP-Link UB500 (`2357:0604`) works: a Remote paired with SYNC, and connected by itself after a restart and after it was switched off. But it was of no use then until it was paired anew, and the
  cursor was moved by nothing: no sensor bar was seen, and the MotionPlus did not start.
- **Fixed:** a Remote that calls opens its two channels itself. The host asked for the second one at the same moment; a Remote that takes both can send its reports on the one nobody listens to. Reproduced with the made-up Remote (0 reports);
  now the host waits, and hears both. That this is what happened on the console is not proven; the log now says when the first report comes.
- **Fixed:** after a restart with the adapter left in, its reset went unanswered for 3 s. USB's packet count of the last session is now cleared first (reproduced with the made-up adapter).
- **Changed:** the adapter listens for a calling Remote every 160 ms instead of every 1.28 s. A Remote that is connected and says nothing for 4 s is let go, so that the next button brings it back.
- **New:** without a sensor bar and a MotionPlus the cursor follows how the Remote is held.
- **Log:** the Remote's battery, what is plugged in, whether it has a MotionPlus, and what moves the cursor.

## 2026-12-29 — Save states: smaller, with their own patches, and started from Home (PC-tested; not run on the console)

- **New:** Save States in a game's menu on Home and in the Library: the game starts from the state that is chosen there.
- **New:** a state made with other Community Patches can be loaded. The game starts again with the state's patches and presets; the player's own choice is back after it.
- **Changed:** what a game's states have in common is stored once, and the pictures the GPU has drawn are compressed better. Three states of a game I own: 343 MiB instead of about 1006. The first one alone is a tenth smaller.
- **Changed:** the format is new (version 2). Older states are listed and can be deleted, not loaded.
- **Fixed:** a state could be shown as another version's when another game had run before. It is now told by the build's identity, not by the libraries loaded so far.
- **In a console's log of build f47905c5:** states of 166 to 764 MiB were made and loaded; the biggest took 13.5 s, 11.8 s of it writing; loading took about 0.5 s.

## 2026-12-29 — A real Wii Remote's pointer in the frontend (PC-tested; not run on the console)

- **New:** a cursor on the launcher's pages, in the In-Game Menu and on the software keyboard. The sensor bar moves it, and without one in sight the Remote's MotionPlus.
- **Fixed:** a Remote that is held turned to a side pointed somewhere else, in games too.

## 2026-12-29 — Home can be arranged (PC-tested; not run on the console)

- **New:** hold Cross on a game to pick it up, move it, and put it down. The order is kept; Sort by Name in the game's menu goes back. A short Cross still starts the game, now when it is let go.

## 2026-12-29 — Save states, stage 4: in the In-Game Menu (PC-tested; not run on the console)

- **What works:** six slots for each game, with a picture, the time and the size. A game I own was played on the PC from its first dialog into its story by loading a state in a new process at each step. Sizes and times:
  `research/08-save-states.md`, "Stage 4 as built".
- **A real Wii Remote is confirmed on a console** (build 2fbe7f26): a USB adapter with an RTL8761B (`37ad:0600`) took its firmware, 30210 bytes in 620 ms, and a Remote was paired with SYNC and played with for five minutes.
- **Fixed in the tests:** the pause test could count the held picture as one of the program's when the pause ended while it was being drawn.

## 2026-12-29 — Save states, stage 3 (PC-tested; not run on the console, and nothing in the menus yet)

- **What works:** what only the GPU has drawn is in a state too, bit for bit and at the resolution it was drawn in, also with a community patch that changes it. A state made in the middle of a picture no longer loses that picture.
- **New refusal:** a state made with other community patches (those that change the game's code or the size of its pictures).
- **Not known yet:** how long it takes and how much memory it needs at 4K on the console. `research/08-save-states.md`, "Stage 3 as built".

## 2026-12-29 — Save states, stage 2 (PC-tested; not run on the console, and nothing in the menus yet)

- **What works:** a state also holds open files, sound, the system's libraries and services, and the GPU's registers and queue. The graphics program goes on in a new process and shows the same picture, to the byte. What is refused:
  `research/08-save-states.md`, "Stage 2 as built".
- **Fixed for every game,** all found by saving and going back over and over, and all three in Cemu itself:
  - **The loader had no lock.** Threads on different cores that loaded a library or looked a function up at once could get one address for two functions, or crash. Now one at a time. The state test looks the same 48 functions up
    from three cores: 2 of 6 runs were wrong without the lock, none of 47 with it.
  - **The system's request buffers** were given back by one host thread while a core took one: a buffer could be lost or given out twice.
  - **`FSFlushFile` and `FSRewindDir`** were written but not registered: a game that called them got nothing.

## 2026-12-29 — Save states, stage 1 (PC-tested; not run on the console, and nothing in the menus yet)

- **What works:** a program's threads, memory, clock and alarms are saved, and a new process goes on from there with the same results. What it does, refuses and leaves for later: `research/08-save-states.md`, "Stage 1 as built".
- **What changes for every game:** the In-Game Menu's pause now stops a core only in its idle loop, no longer between two slices of a thread.
- **The suite** gives the PC's Vulkan driver an empty cache of its own: code from another processor in it had stopped the graphics tests.

## 2026-12-28 — USB Bluetooth adapters with a Realtek chip (PC-tested; not run on the console yet)

- **A console run** with two adapters, `2357:0604` and `37ad:0600`: both were found, opened, and answered; Cemu then refused them, because their chip needs a firmware at each power-up. Both are RTL8761B adapters:
  the first is in Linux's btusb table, the second in Dolphin's.
- **Now Cemu loads it.** `input/bluetooth/Realtek` picks the program for the chip's cut out of the firmware file and cuts it into pieces; `RemoteHost` sends them and sets the adapter up anew. The RTL8761C's file has the same
  form, so it is taken too. The files are not in this repository or in the title folder: `frontend/BluetoothFirmware` fetches them from linux-firmware once (pinned revision, SHA-256).
- **Checked on the PC:** what is sent is byte for byte what Linux's btrtl sends, for both chips and each of their cuts; a made-up chip that works only after a right load; the download, a damaged file, no network.

## 2026-12-28 — Cemu main f1e764eabd1c merged (PC-tested; not run on the console yet)

- **16 commits** since c9f3f1b43562. Used on the console: range checks in the memory, graphics, sound, file and GamePad functions; a disc image's link entries are left out when a folder is read;
  the Wii U's error window also closes with A in the game's own input; motion and rumble settings are kept for a controller that has neither; four corrected Skylanders numbers. The rest is Cemu's desktop
  window, its other platforms and OpenGL.
- **Not taken as it is.** The new check that a texture's smaller levels have an address stops the emulator also where their data is never read, and a game that ran before would stop there. Here only an address
  outside the Wii U's memory stops it. Dear ImGui's old list of buttons is not cleared at each frame: the port sends its buttons as events.
- **Guest memory** has a guard space behind its 4 GiB now. `mapper` reserves it in that size, and the boot log still calls it guest memory.
- Sound stays on the console's own output: Cemu's new default (Cubeb) is for the platforms that have it.

## 2026-12-28 — Firmware 14.00 to 14.42 (PC-tested; not run on such a console)

- **What stood in the way.** Two helpers do what the title may not: one opens the USB drives and all of `/data`, the other writes the shader caches. Their start-up code ends them before
  `main()` on a firmware it does not know. The SDK's installer keeps the ready-made start-up code of its release v0.45, which stops at 14.10; the source next to it already had 14.20 and 14.22.
- **Now** `setup-sdk.sh` makes that start-up code from the source, with what upstream (ps5-payload-dev/sdk, ca939c8) has added since: 14.23, 14.40 and 14.42, and three faults
  in it put right (`patches/PS5_PayloadSDK/0004`). OGBox found the same fault in its helpers and does it the same way.
- **Random addresses.** From 14.00 on the console loads a title and its modules somewhere else at each start (kstuff-ng up to 1.06 leaves it so; its newest source turns it off). OGBox needs fixed
  addresses for its games. Cemu does not: guest memory, the recompiled code and the driver's memory go wherever there is room, and nothing in the title names an address of its own.
- **In the boot log:** `loaded at:` with the program's and libc.prx's addresses. A helper that does not answer is no longer reported only as a missing payload loader.
- **On the PC.** `helpers' firmware` runs the helpers' real start-up code with 30 firmware versions; with the old one it fails for 14.20, 14.22, 14.23, 14.40 and 14.42.
  `mapper` has 600 starts with the program and modules at random addresses. TESTING 5.75.
- **The motion fix of 2026-12-27 works on the console.**

## 2026-12-27 — A game is not stopped while it saves, and covers from a folder (PC-tested; not run on the console yet)

- **The fault.** Return to Library, Restart Game and the PS button's menu stopped the game wherever it was, also half way through a save. A paused game can then be closed with the console's
  own menu, and its save stayed cut.
- **Now** (`saves/SaveWatch`) the Wii U's file system says when a game changes a save. Neither the pause nor the end comes before the save is complete: no change for 1 s of the game's time, 3 s while a
  changed file is still open. The In-Game Menu says so meanwhile. After 30 s of writing without a pause a game can be stopped between two writes.
- **On the disk.** What a game writes to a save leaves the process at once, and is synced when the save is complete. A file a game leaves open when it ends is closed (Cemu never closed it).
- **Not covered:** Close Game in the console's own menu within the second or so the game still needs, a crash, and the power.
- **Covers.** Each start opened every game for its icon. The icon is now kept in `<data>/covers` the first time and read from there (`frontend/CoverCache`), 64 KB a game, written once.
- **On the PC.** `save watch` (20 checks), `save and close` (a program that saves slowly, ended half way: whole with the watch, cut without it), `covers`. TESTING 5.73, 5.74.

## 2026-12-27 — Saves copied, exported, imported and deleted (PC-tested; not run on the console yet)

- **What.** Library › Saves only listed the saves. Now each account's save can be copied to another account, exported to a ZIP file, imported and deleted, from there or from a game's menu.
- **The ZIP file is PC Cemu's**, in both directions. Folders and a Wii U's backups can be imported as well, also from a network share.
- **Not as on the PC.** PC Cemu deletes the save that is there before it unpacks the new one, and leaves out empty files. Here the new save is written completely first and changes places with the old one then;
  one that was moved aside when the app ended comes back when the page is opened.
- **On the PC.** `saves` in the host tests: 44 checks, with a full drive, a damaged ZIP file, names that lead out of the folder and an app that ended half way.
  `saves service` does every action once on Cemu itself (`--saves-test`). The pages are in the preview. TESTING 5.72.
- **Save states** are on the roadmap, after the saves: research/08.

## 2026-12-27 — The motion did not work with the change below (PC-tested; not run on the console yet)

- **The report.** With the entry below, motion aiming is completely broken on the console. Before it, aiming worked.
- **A fault of that change.** The gyro's drift was learnt only from a second in which nothing moved by more than 0.02 rad/s. A hand trembles by about that much, so with the
  controller held it was never learnt. Simulated with a drift of 0.03 rad/s: 103 degrees a minute are left, against 0.5 with Cemu's average.
- **How it learns now.** I read how Porpoise treats a DualSense (commit e22d77fa) and wrote my own: at rest in a hand (under 0.04 rad/s, smoothed, for 0.4 s, gravity steady) it follows the gyro slowly,
  put down it takes the average of a second, and until the first rest Cemu's average holds. The same simulation leaves 0.6 degrees a minute, and a slow aim still arrives whole.
- **`accXY` is Cemu's again (level).** I had taken its meaning from the Wii Remote's library. Nothing here confirms it for the GamePad, so what a game misses when the pad is raised is open again.
- **Order.** Each batch of samples is sorted by its time, as Porpoise does.
- **Which of these broke it on the console is not known.** The boot log has an `input: … motion:` line now, after 10 seconds and then once a minute: the gyro, the drift, what the game gets.

## 2026-12-27 — The GamePad's motion: tilting up and down, and slow aiming (PC-tested; not run on the console yet)

- **The report.** In a game played with the GamePad's motion, some of it does nothing, such as raising and lowering the controller.
- **The tilt was never sent.** A GamePad tells a game how far it is tilted up or down in a value of its own (`accXY` in VPADStatus). Cemu sets it to "level" and leaves it there.
  Now it is worked out from gravity as the Wii U's library for Wii Remotes does, smoothing included. That the GamePad's library smooths the same way is my assumption.
- **A slow aim was taken for drift.** Cemu subtracts the average of every turn below 20 degrees a second as the gyro's error. A slow turn of 30 degrees reached the game as 20 to 24 in the test,
  and as less in the first second. Going up slowly and back quickly left an error behind. The DualSense's drift is now learnt only from a second in which it lies still.
- **The Wii Remote.** Its tilt (`accVertical`) went to 0 when it was rolled to the side. It has the same sum now, held sideways too, and so does a real Wii Remote.
- **Not changed.** The directions agree with the values Cemu captured from a real GamePad. Lifting the pad straight up without a tilt was in the acceleration before, and is.
- **On the PC.** 16 new checks in `--input-test`; 7 of them fail with the behaviour before. `src/input/motion/PS5Motion.h`; TESTING 5.71.

## 2026-12-27 — A game's very long function ended the title (PC-tested; not run on the console yet)

- **What.** A game closed the app a second after its start, both times with a trap in `_sortSegmentAllSubrangesLinkedList`: Cemu's register allocation keeps the pieces of a segment
  (code without a branch) in an array of 4096, and stops the program when there are more. Cemu itself has that limit too.
- **Fix.** The list grows. That alone was not enough: every piece starts its segment over, and a function of 24,000 instructions took 21 s. A segment of more than
  4096 instructions is now cut into parts of 512 before the registers are given out: 0.2 to 0.3 s. Functions without such a segment get the code they had.
- **On the PC.** `loops=long` (guest/src/loop_tests.c) runs such a function against the same rounds in a loop: the build before ends with the same trap, now the results are the same in both
  recompiler modes. TESTING 5.70.

## 2026-12-27 — System Updates: new versions of Cemu PS5 from GitHub, and What's New (PC-tested; not run on the console yet)

- **What.** The dock's Community Patches button is System Updates now: Cemu PS5 itself, the community patches and What's New. It flashes and jumps while something
  new waits. FRONTEND.md says how it works.
- **From Crux2.** The updater and its way of installing (renames with a journal, undone after a power cut) are Crux2's. It reads GitHub's answer and the ZIP with this port's own readers
  (`gfxpack/MiniJson`, `mods/ZipFile`), so the title needs no new library.
- **On the PC.** `title_update_test.cpp` (871 checks, with the sanitizers) plays GitHub and the title folder: wrong checksums, ZIPs that must be refused, no space, a cancelled download, and a
  power cut at every one of 28 places in the renames, each put back exactly. The page's states are checked and drawn in the preview.
- **What only the console can say.** The download itself, the renames in `/data/homebrew` and the first start of a replaced `eboot.bin`. All three need a release on GitHub; there is none yet. TESTING 5.69.

## 2026-12-27 — Smears behind a moving camera: an occlusion query's answer went to another object (confirmed on the console)

- **The report.** In one game the floor leaves copies of the weapon and the furniture behind when the camera moves. I took it for the video's compression at first; that was wrong:
  a clip recorded by the PS5 has it too. Measured in it, the floor stands still for up to nine pictures while everything else moves: it is not drawn in them, and the old picture stays.
- **The cause.** The game asks how much of each object is seen (`GX2QueryBegin`), reads the answers in the same picture and leaves out what has 0. In the next picture it hands the
  same result memory to other objects. Cemu writes an answer whenever the host's GPU is done, without a look at whose memory it is by then: a hidden object's 0 of the picture
  before made the floor invisible. Read in the game's code, and shown with a program of my own on the PC, not yet on the console.
- **Now (`LatteQuery.cpp`).** Every query has a number, in its memory too, and an answer goes only to the query it was asked for. A late one is dropped, and the game draws the object.
  The GPU thread looks for answers as soon as it waits for anything, not only at the next vsync. Nothing waits longer than before.
- **Two more in the same place.** A query begun while the one before on its memory had no answer yet was taken for that one, and both counted together. And a query inside another
  was listed twice, counted twice and freed twice.
- **On the PC.** `answers=1` to `3` in the graphics test (`late_answers` in run-gfx-test.py): before, wrong counts from the third picture on (a hidden square's 0 for a visible one, and the
  other way round) and a crash (signal 11); after, no wrong one in 2700. The log's `perf:` lines count the answers and those that came too late. TESTING 5.68.
- **On the console (7e532dc0, 2026-12-27).** The smears are gone. In six minutes at 3840x2160 up to 15 answers a picture came too late and were dropped; 59.9 to 60.0 pictures a second after
  the first minute.

## 2026-12-27 — A game with more memory than a Wii U no longer crashes at a small texture (PC-tested; not run on the console yet)

- **The report.** With a community patch that gives a game more main memory, the app crashes when a saved game is loaded.
- **The cause was mine.** A texture without a base level (a game that streams its textures) got a made-up address between 0x50000000 and 0x92000000 in Cemu's texture cache,
  where a Wii U has no memory. Such a patch puts memory there. A real texture at one of these addresses was then taken for one without a base level: nothing was loaded, its
  image never got memory, and the driver crashed when it was drawn to.
- **Now.** The made-up addresses are in the range of the programs' code, where no texture is; each mip chain has one of its own, also one in the memory that such a patch adds.
  And the first level of a texture is never past its last, so every image gets its memory.
- **On the PC.** The graphics test program with everything above 0x50000000 crashed the same way (signal 11) with the code before, in both scenes tried. After: the pictures are the
  same to the byte as in a Wii U's own memory, no validation message (`more_memory` in run-gfx-test.py). TESTING 5.67.

## 2026-12-27 — New vertices and uniforms without a copy between two draws (PC-tested; not run on the console yet)

- **Before.** Cemu copies changed vertices and uniforms into its buffer between two draws: the render pass ends, the GPU finishes, copies, begins the pass again. A
  game at 3840x2160 that dips below 60 has 66 to 99 of these a picture, 0.8 to 1.5 ms of the GPU's time by the console's log.
- **Now (`vulkan/BufferUses.h`).** The renderer knows which command buffer last used each KiB. What nothing unfinished uses, the CPU writes itself; what only
  earlier command buffers use is copied ahead of the one being recorded; only what a draw of the same command buffer needs unchanged is copied between the
  draws, as before. Every draw reads the same bytes.
- **On the PC.** The graphics test program with 300 draws: 37.3 copies between draws a picture before, 0.3 after, the pictures the same to the byte. The GPU thread
  with 9000 draws and 1124 uploads a picture (RADV without a GPU, that thread alone on a core, median of four runs each): 26.2 ms before (26.0 to 26.6), 25.8 ms after
  (25.3 to 26.0): the ranges touch, so I claim no gain for that thread at a game's 66 to 99.
- **What only the console can say.** In that game's slow pictures the GPU waits for draws until about 9 ms and then works without a pause to the end; copies saved in the
  second part make the picture shorter, copies saved in the first don't. The log now has that part ("its longest stretch without a wait for draws") and how each
  picture's new data went ("vertices and uniforms new"). TESTING 5.66.
- **Tests.** `buffer_uses_test.cpp` (random draws and data against a GPU that runs late: it found that data a carried-over draw reads was written too soon), and a uniform
  block that the GPU changes between draws, in all three ways, with the validation layer (`rewritten_blocks` in run-gfx-test.py).

## 2026-12-27 — The GamePad's microphone (PC-tested; not run on the console yet)

- **Before.** A game that opened the GamePad's microphone heard silence, or noise while a mapped "blow mic" was held.
- **Now.** It hears the first controller's: the DualSense's own or its headset's, through libSceAudioIn (voice chat, 16 kHz mono, 256 samples at a time: the
  call that opened it on the console in PSFlycast), brought to the GamePad's 32 kHz. `src/audio/PS5MicrophoneAPI.cpp`, behind Cemu's own microphone interface.
- **On by default**, with Cemu's Device row in Settings > Audio to turn it off. It is open only between a game's MICOpen and MICClose.
- **"blow mic"** still works, now beside the microphone.

## 2026-12-27 — Remap Buttons, inverted sticks, the DualSense's buttons as pictures (PC-tested; not run on the console yet)

- **Remap Buttons.** Triangle on a player opens every button of its controller on one screen, each with a picture of what is pressed for it. The rest of the
  player's rows moved to More Settings, on Options.
- **Inverted sticks.** Each stick has Invert for up and down and for left and right. It changes the two mappings of the axis over, so it is kept in Cemu's
  own controller file and in the profiles, and Default Mapping undoes it. The right stick as a Wii Remote's pointer is not a mapping: Invert leaves it.
- **Pictures for words.** Every hint and sentence that named a button has the button itself: "PS5 Button Icons and Controls" by Zacksly (CC BY 3.0), as a
  font made by `ps5/tools/make-button-font.py`. The pack's PS logo is left out.

## 2026-12-27 — The phone's code in the place of Screenshot (PC-tested; not run on the console yet)

- **In-Game Menu.** The Screenshot tile is gone: the console takes screenshots. Phone GamePad has its place: pressed, the tile opens with the QR code in it; pressed again it closes. The row in Settings
  does the same, and the page of its own is gone. It is no longer
  in More; a kept order of More goes on without it. A screenshots folder from before stays where it is and moves with the data folder.

## 2026-12-27 — A driver that stopped waiting for the GPU; a shake is a shake (PC-tested; not run on the console yet)

- **The report.** A game whose geometry shatters and flickers in every frame, in the build of commit `f496cef1`.
- **What its capture says.** The capture waits for the GPU after each copy and then reads it. In 167 of the 168 uniform blocks that were not what the CPU had uploaded, the
  bytes are what the buffer held before the copy: the wait came back before the GPU was there. Two earlier captures have none.
- **The cause (`PS5_Mesa/0039`).** The driver asked for the last submission first and for the GPU's marker after it. With a submission of another thread in between, and
  the GPU done with that too, the 32-bit difference went round and "finished" was 2^32 ahead of everything, for as long as the process ran. No fence waited any more, and
  uniform, upload and vertex memory was written again while the GPU read it. Since `0038` the submits come from a thread of their own, which made it likely. The marker is
  read first now.
- **Proved on the PC.** `ps5/tests/driver/run-queue-poll-test.sh` runs the driver's own function beside a submitting thread: the old one runs ahead at once, the new one not in
  20 million polls. That it was the whole of the flicker is for the console to say (TESTING 5.63).
- **The Wii Remote's shake.** R1 as a shake is gone: the DualSense's motion is the Wii Remote's, so shaking it is enough. The host test shakes it along each axis, upright and
  sideways, and reads KPADRead.

## 2026-12-27 — Real Wii Remotes by Bluetooth (PC-tested; not run on the console yet)

- **What it is.** A small Bluetooth host of my own for one kind of device: a USB adapter is driven over HCI, a Wii Remote is found, paired (SYNC or 1+2) and connected, and
  Cemu's own Wiimote code gets its reports. FRONTEND, "Real Wii Remotes", has the player's side.
- **Adapters.** Those that work without firmware (CSR8510). One that needs a firmware file is named and not used; I ship no such files.
- **The console's own chip** is a second way, off until the player turns it on, because the system uses the chip for the DualSense at the same time. TESTING 5.62 has the
  careful order for the first run.
- **In Cemu.** Its Wiimote provider sleeps until a report comes, starts its threads with the first Remote, and turns a MotionPlus on when the player's Wii Remote has one (Cemu
  detects it and reads nothing from it). A PC build is as before.
- **Read, not copied.** NOTICE names the projects I learned from. No code of theirs is in it.

## 2026-12-27 — Mods that are programs: `.cemod` (PC-tested; not run on the console yet)

- **What runs.** Add Mod... takes a `.cemod` package as well: a WUPS plugin (`plugin.wps`) or a PowerPC program (`mod.elf`), trusted or isolated. It starts with the game and is
  taken out when the game ends. FRONTEND, "Mods that are programs", lists what a mod can ask for and what is not there.
- **The player is asked first.** Turning one on shows what it wants. The answer holds for that file and those permissions only; without one it stays off.
- **From CemuExtend** (MPL-2.0, `ps5/notices`): the package's reader, the WUPS and WUMS parts, the function patcher and the calls' host side. Its library and its SDK have no license, so
  none of their code or headers is copied: the numbers and layouts a mod sees are interface facts, which I wrote down in a file of my own (`Cex2Wire.h`).
- **What I changed in it.** A mod's own end runs on one of the game's threads, with five seconds at most, so one that never ends cannot hold the game's end. An isolated mod had
  a picture's 1 ms for its start and nothing for its end, so on a busy machine it did not start now and then and never ended well; both have a quarter of a second now.
- **Without one.** Cemu's own code asks `g_cemodActive` and goes on as before.
- Tests: `cemod` (packages, answers), `mods`, and `cemod in a game`: a small game with each kind of mod, on both ABIs, three starts in one process, with a fault, a broken
  package, and a plugin that never ends. Not tested: a mod that somebody else built, a WUMS module's plugin, HTTP from a game.

## 2026-12-27 — Controllers as pictures, a Wii Remote that works, and the menus as tiles (PC-tested; not run on the console yet)

- **Controllers.** The page starts with the four players and what each holds, and one is changed with three presses. The rows of before are under Triangle. The In-Game Menu's
  Controls starts with the same choice and is the first entry of More.
- **The Wii Remote.** A DualSense as a Wii Remote was upside down to a game: Cemu gives a gamepad's gravity to KPAD with the sign of the GamePad's own frame. The pointer
  was there only while a finger lay on the touch pad, and motion was off at first, so nothing could be shaken. After a restart a Nunchuck had no stick for
  games that use WPADRead, because the profile's device type was read without its data format; with a MotionPlus the same call gave no buttons. All of it is put right
  behind the port's guard (`WiimoteController.cpp`, `WPADController.cpp`, `PS5PadController.cpp`).
- **A controller's type changed** added the player's DualSense to the new controller twice, and twice again at the next change. Each is there once now, without the last type's leftovers.
- **The menus.** Options on Home listed Home, Library, Settings and About, which the dock has already. It has Controllers, Phone GamePad, Add Games, Refresh Games, Color and Close
  Cemu now, and Square on a game its six pages, as tiles with a line about what each is for.
- Tests: `input profile` reads the Wii Remote as a game does; `ui preview` chooses every kind of controller, on the page and in the In-Game Menu.

## 2026-12-27 — Game updates from Nintendo's servers (PC-tested; not run on the console yet)

- Square on a game, Game Update (`ui/UpdatePage.*`, `frontend/UpdateServices.*`, `updates/Package.*`). No account files: the list of contents and
  the ticket of an update are public, which Cemu's Download Manager uses too once it has signed in.
- Cemu's way writes an update twice and reads it twice. Mine decrypts, checks and writes each block as it arrives: 3.25 GB are written as 3.25 GB,
  and no second copy has to fit.
- Plain HTTP, so nothing is believed before the signature: the list's signer, under the CA certificate whose key is known by its SHA-256.
  I took that key from a real update's certificates and compared it with a copy published elsewhere, which I fetched over HTTPS: the same.
  Cemu checks the first two levels of a block's hashes; mine goes through all four, to the signed list.
- Tests: `updates` (32 checks, sanitizers: a package made there, 219 broken connections, damage at every level, lists that lie), `game update`
  (a server with a made-up title's update: first install, over an older one, with drops, refused, cancelled, damaged; each file as Cemu's own reader has it).
- `game update` found that the version shown after an update over an older one stayed the old one: Cemu's title list keeps what it read once in a run. It takes the
  newer one now, also for an update copied by FTP and Refresh Games (`TitleList.cpp`).
- A real update's list was read and its signature checked. A real update was not downloaded whole: that is TESTING 5.58, on the console.

## 2026-12-27 — Mods, and draws that reach the GPU sooner (PC-tested; not run on the console yet)

The console's log of 286965f0, a large game at 3840x2160 for 300 s: 58.80 pictures a second, five minutes of 59.08, 59.77, 58.92, 58.73 and 57.56. In
the slow stretches (55.6 to 56.6) a picture takes 17.8 ms: the GPU has nothing to do for 4.4 to 5.8 ms of it while the next draws are recorded, then the last 7 ms of
its work are left, and the game waits for them in `GX2DrawDone`. The GPU as a whole is at 67 to 69%.

- **A submit costs the GPU thread a quarter (`PS5_Mesa/0038`).** `vkEndCommandBuffer` waited for the driver's recording thread. That thread now ends the command buffer and
  submits it, in order. One submit of the 1500-draw scene on the PC, median of 2000, two runs each: 81,936 and 83,782 cycles before, 21,814 and 20,810 now.
  The command streams of four scenes are the same (`driver-recording.py check`).
- **Early submits are back.** They were taken out on 2026-12-25 because each cost about 85 us on the console. Now, once the GPU has run all it was given, what is recorded goes out from 96
  draws on, not at 300. How much of the 4.4 to 5.8 ms this wins is the console's to say.
- **CPU Profiler:** the library functions a game calls have their names ("the game's call of coreinit::..."); all 3183 of them were one name, `cafeExportCallWrapper<>`.
- **Mods:** a page for each game (Square, Mods) that adds a mod from a folder or a ZIP file, turns it on or off, orders and deletes it; FRONTEND, "Mods".
- Tests: `mods` (37 checks: the list, order, ZIP files with every kind of damage, ZIP64, refusals), `gfx` (a program reads the mod's file, the higher one of two, and the game's own again
  after the title's end), the UI preview in both themes.

## 2026-12-27 — The first start asks who plays

- **Create Your Account** comes after the data folder's question and before the community patches: Mii name, Mii, birthday, gender, country, then Skip or Done. It edits the account Cemu makes by itself, through the same code as Settings › General › Active account.
- It comes once: `Launcher/AccountAsked` in `settings.xml` keeps the answer. It also comes in an older installation whose only account is still as Cemu made it, and not while the data folder's drive is not there.
- The countries are listed by name, sorted; Cemu knows only their codes.
- Tests: the UI preview (first start, missing drive, later start) and `--input-test` with the real accounts and `settings.xml` (84 checks). Not run on the console yet.

## 2026-12-27 — Recompiler: translates 2.3 times as fast, and its code is smaller and returns faster

- **Why:** the console's log of e312d1d2 has 71,003 functions of a large game reached in its first 30 s, with up to 19,785 of them waiting for the recompiler. In the busy places later the third Wii U core is at 92 to 96% in translated code, spread over
  many functions, while the GPU is at 64 to 67%.
- **Translating:** everything a function's translation allocates comes from one pool that is given back at once (`IMLMemory`), and the register allocator and the optimizer use tables and bit sets by register number in place of hash maps. For the 84,220 functions
  of a game's program with two threads on the PC: 12.6 s before, 5.5 s now (work: 24.9 s, 10.9 s). Up to there the code that comes out is the same, byte for byte, but for 40 import stubs, which also differ between two runs of the old build.
- **The state's layout:** what translated code uses all the time lies in the first 224 bytes of `PPCInterpreter_t`, and RSP points at `gpr` (`HCPU_BIAS`), so most accesses hold their distance in one byte. No more than 128 bytes may lie below RSP: the kernel
  leaves only those alone at a signal.
- **Loads nobody reads:** after a call every register was loaded for all later segments, also where each writes it before it reads it. `IMLRA_RemoveUnneededLoads` leaves those out.
- **Calls and returns:** both were jumps through the table, and the processor had to guess where a function that many others call returns to. They are CALL and RET now, in pairs, and the code a call returns to lies behind it. Where a return goes still comes
  only from the table. This costs some size.
- **Size of the 84,151 functions' code:** 167.3 MB before, 151.5 MB with the layout, 147.0 MB without the loads, 152.8 MB with calls and returns.
- **Speed on the PC** (`speed=1`, multi-core, three runs of each build in turn, ms, before and now): a thread that yields alone 2.2 to 5.4 and 0.7 to 0.9; with a waiting thread of lower priority 5.1 to 9.8 and 1.3; between two threads 38.7 to 50.6 and 32.7 to 33.7;
  `returns` (new: 4096 functions that call 64 shared ones) 14.8 to 14.9 and 11.4 to 12.8; `calls` 17.9 to 18.3 and 17.0 to 17.3. `objects`, `matrix`, `copies` and `library` show no difference larger than their spread. Against the step before them, CALL and RET made
  the change between two threads no faster, perhaps 1 ms slower.
- **Checks:** 87 of 87 results of the CPU test program and 14 of 14 loop tests, on pc-core and pc-ps5abi. For the loads, a check that was only built for this marked each register whose load is left out, and followed every path: in 83,600 functions none of 19.8 million
  reads finds such a register. With a fault put in on purpose, the same check finds 10,413.
- Not run on the console yet: whether the first minute and the busy places gain is not known.

## 2026-12-26 — Return to Library: the recompiler never finished one function (console run of e312d1d2)

- **What the log says:** the title's end waited in `the recompiler's threads`, and the return address there is behind the join of the third of the three threads. Two had ended. The memory, which I had taken for the cause twice (cef0f098, e312d1d2), is only touched after that.
- **The cause:** the register allocator never came back from one function. Where a function is entered at a conditional branch, and every register of the PC's processor is loaded there for the code after it, the branch's own condition finds no register
  free. The allocator looks for a value to put back into memory among those that live already where the condition is needed. The loaded ones start at the same place, come after it in the list, and were never looked at. So nothing changed and it tried again, for ever.
  Upstream has the same code. It is rare: one of 48,000 places in a game's program that I had it start at.
- **Why now:** since d2ee1cec every function of a game is compiled before the game reaches it, not only those it runs, and c025c7cc changed what the allocator is given. The run of d2ee1cec that ended the same game well had only the first. Which function of which game it is, no log says.
- **It cost more than the exit:** the thread worked at that function for the rest of the game, on the processors the game's other threads use.
- **The fix:** the allocator also looks at the values that start at the same place, and puts the cheapest back. And it has an end now: a function that takes 8 attempts for each instruction stays with the interpreter and gets a line in the log. The most
  attempts any function of a whole game took was one for every eight instructions.
- **Tests:** `loops=entered` (`run-loops-test.sh`, both modes): the build before stops at the title's end in the same step as the console, this one ends in a few ms and its results are right. A game's program compiled from 50,000 of its conditional branches, and again
  with 15% of its instructions exchanged at random: no thread stuck, no function left to the interpreter. The new way is only taken where the old one changed nothing, so no other function's code changes.
- **The large game at 3840x2160 in the same run, 563 s:** 58.83 pictures a second in the first 46 s, then 59.88, 59.95, 59.95, 59.93, 59.95, 59.80, 59.40 and 59.84 in the minutes after (the pace is 59.94). In the slowest minute the third Wii U core was at 92%.
- What e312d1d2 changed stays: a game's memory is kept for the next one, and an end that does not come closes the app. Not run on the console yet.

## 2026-12-26 — Return to Library still hung with build 5eb79480 (console run)

- **Where:** the log's last line is `title's end: the recompiler`. What follows there: its threads are joined, its functions deleted, and its code memory and jump table given back. The system's log has no crash. All four logs that end this way are from builds since
  c025c7cc; that build put the code memory and the table in blocks of 2 MiB. cef0f098 changed how the table and the game's memory go back, not the code memory, so its explanation was at best half of it. Which call hangs is still not known.
- **The change:** nothing of the three is unmapped any more. The code blocks, the jump table and the game's memory stay for the next game: `BackendX64.cpp` takes an earlier title's code blocks first, and GuestMapper keeps whole blocks of 2 MiB and clears them at the next commit.
  A game's memory therefore stays in use in the library, which has gigabytes to spare.
- **If it is something else:** `title's end:` has a line for each part of the recompiler's end now, and a part that takes over 20 s is written up with where its thread is; then the app closes through the shell (`TitleEndWatch`, diag/StuckCore.h).
- **Also in the log:** a read in another page of the game's memory takes 12.9 ns. The PC has 23 to 24 ns without large pages and 8 to 10 ns with them, so the blocks probably have large pages; the two processors differ, so this is not certain.
- **Tests:** the mapper's (295 checks), a title's end that is held on purpose (`run-loops-test.sh`, title-end). Not run on the console yet.

## 2026-12-26 — Textures of a game that streams them

A game's characters changed color from picture to picture, in red, green, yellow and white. A capture of one frame shows
why: in all 327 uses of a texture whose sampler is kept away from the base level (`minLod` 1 or 2), the draw had the texture
of the draw before it, while 823 of the 2,275 other uses changed it. Such a texture has no base address: its
largest level is not in memory yet, and only the mip chain has an address. Cemu took the missing address for no texture at all.

- `LatteTexture_updateTexturesForStage` takes the address of the mip chain then, and the texture gets a place in the cache
  where the Wii U has no memory (`LatteTexture_ps5BaselessAddress`). The levels the sampler can't reach are never read.
- The check for changed data covered the base level alone. A smaller level that was still being filled when the texture was
  loaded stayed so. Values from every level are compared now, four per texture and picture, and all of them after a
  `GX2Invalidate` of the mip chain's memory, which was not heeded either. Memory that goes on changing is looked at less often.
- The capture also shows noise on one surface whose textures it does not hold. The second point fits it, but is not proven.
  A capture now holds the game's own textures of all draws.
- Test: `levels=1` in the graphics test program. The build before draws the old texture and the old levels, this one the right ones.
- The game's default profile kept it on one emulated processor at a time. With three, on the console: 9 to 46% of each in use
  where one processor had been at 100%, no crash in 91 s. The three regions' profiles leave the choice to the setting now.

Not run on the console yet.

## 2026-12-26 — Return to Library hung with build c025c7cc; the large game at 60 (console run)

- **The large game at 3840x2160, CPU Profiler off, 366 s of play:** 57.93 pictures a second in the first 47 s, 58.82 in the minute after, then four full minutes at 59.94, 59.94, 59.94 and 59.92 (the pace is 59.94), with 1 to 4 late pictures each. The best
  full minutes in earlier logs were 59.79 to 59.81. The busiest Wii U core is at 84 to 93%. Another walk than in earlier runs, so the difference is not a measurement of one change. The last 5 s before the menu had 55.4: 2 s at 84%, waiting for the game's commands.
- **The hang:** the log ends in the title's shutdown, after the sound output closed. The GPU thread had ended. What follows there gives the recompiler's and the game's memory back.
- **The likely cause:** `0003` of the SDK patches made that memory blocks of 2 MiB, and it was given back in pieces of 64 KiB, each cut out of a block's mapping. No build before did that, and the same shutdown worked in all of them. The other change that touches it, the
  yield, was tried on the PC: 16 ends in the middle of its loops, 8 of them from the pause, all clean. The kernel's side cannot be tried there, so this is not proven.
- **The fix:** a block is unmapped and given back whole, in one call, as the heap's and the code's memory always were. A piece decommitted alone is zeroed and closed, and its memory stays with the block. The layer and GuestMapper with a game's whole memory map, three
  times over, on the PC's stand-in for the kernel: 930 unmap calls a title's end, nothing left.
- **Lines for the next time:** `title's end: ...` before each part of the shutdown.
- **The `MEM2 memory` line said 144.2 ns, which means nothing:** its addresses fell into a few sets of the cache once the memory was in one piece. They are spread now (PC: 23 to 24 ns without large pages, 9 to 12 with them).

## 2026-12-26 — Less work for the emulated CPU (PC-tested; not run on the console yet)

The large game at 4K misses 60 where two Wii U cores are at 99 to 100%. By the console's profile they are in the game's own translated code (68% and 84% of their time), with a flat profile: no function to fix, so the code of all of them has to
get cheaper. Nothing here changes a result.

- **The recompiler's x86 code:** a PowerPC compare writes up to four bits, and each was a compare of its own; it is one now (integer and floating point). A single-precision instruction writes both halves of its register, and the second half's
  copy is left out where nothing reads it. Copies of doubles no longer wait for the old value of their target. Additions into another register are one instruction, as are multiplications by a constant.
- **OSYieldThread on cores 0 and 2:** with no other thread to run, the thread goes on where it is, where before it was stored and loaded again with the scheduler's lock held. It was 8% of core 2's time.
- **Thread changes:** an idle core reads its count of ready threads without a break. That count shared a cache line with the next core's, which had to get it back at each change of threads. The counts, the pause flag and the scheduler's lock have
  lines of their own.
- **Library calls:** the core's state is passed on, where before it was looked up through the console's emulated thread-local storage at each call.
- **Memory (SDK patch `0003`):** the game's memory and the recompiler's jump table are in blocks of 2 MiB, so the kernel can give them large pages. Whether it does is not known: the boot log has a line for it ("MEM2 memory: ... ns for a read in another
  page"). On the PC it is 23 to 24 ns without large pages and 8 to 10 ns with them.
- **Measured on the PC** (`speed=1`, build 73821d4a and this one by turns, shortest times in ms, same checksums):

  | Work | Before | Now |
  |---|---|---|
  | objects in a list | 23.6 to 25.3 | 19.6 to 21.6 |
  | matrices | 19.9 to 23.8 | 15.5 to 15.9 |
  | small functions, copies, library calls | | no difference beyond the spread |
  | OSYieldThread, no other thread | 35 to 49 | 4.3 to 6.1 |
  | OSYieldThread between two threads | 78 to 89 | 46 to 56 |

  The code of 12,433 functions of a 37 MB game program is 5.5% smaller. The CPU tests give the 87 sums they gave before in both recompiler modes. What this is worth in pictures a second needs a console run.

## 2026-12-26 — A texture without a height ended a game (PC-tested; not run on the console yet)

- **The console run of build d2ee1cec:** the freeze of the entry below is gone. The log names the corrected call, and the game went from its menus into play. About 90 s after Play the app ended: a division by zero (SIGFPE) in the driver's
  `ac_prepare_compute_blit`, in a copy of a 320x180 color buffer into what the log called 320x1.
- **The cause (`LatteRenderTarget.cpp`, the same in upstream Cemu):** the Wii U's registers have a color buffer's padded size only, so Cemu takes the height from the scissor box. A draw clipped to nothing has a scissor box of height 0, and Cemu
  made a texture of 320x0 and copied the buffer into it. The log prints sizes of at least 1. The driver finds no layout for such an image, reports success all the same, and the copy divides by the block size it does not have. The PC's
  drivers let it pass.
- **The fix:** an empty scissor box is no clue to the size, and the buffer keeps the one its registers give. A `GX2CopySurface` of no width or height, the other place that could ask for such a texture, copies nothing.
- **Test:** `strips=1` in the graphics test (one buffer, clipped to all, nothing, two thirds and one third; `clipped_draws` in `run-gfx-test.py`). With the driver's code for the console's layout, on a GPU that does nothing, the build before
  ends in the same function with the same signal; this one does its 60 copies. On lavapipe the build before gets 124 messages from the validation layer, this one none.
- **The first minutes in that run:** 108,817 functions were compiled ahead of the game in 27.8 s, but up to 39,036 still waited in the first 30 s (41,862 before): little changed at the very start. The pace a minute before the crash was
  55.6 pictures a second, with a community patch for 60.

## 2026-12-26 — The 60 FPS patch that froze its game, and slow first minutes (PC-tested; not run on the console yet)

- **The freeze:** the console run of build 645d62da froze in the same game with the same community patch, 46 s after Play. The stuck core's report shows IP and LR at one address, whose instruction is `blr`. The patch writes `bla` over the instruction right
  before that return, in a function that does not keep its return address: the call puts the `blr`'s own address into LR, and the `blr` then jumps to itself for ever, on a Wii U as well. It happens when the game takes that branch of the function. The
  entry below took it for a loop that waits for another thread; that was wrong for this game, and its fixes could not help here.
- **The fix (`GraphicPack2PatchesApply.cpp`):** once a patch group is written, a `bl` or `bla` of the patch with a `blr` right after it is made a jump (`b`, `ba`). The called code then returns to the function's caller. The log names each one.
- **Test:** `patched` in `loops`: a pack like it on the CPU test program. The build before runs into the time limit in both CPU modes, this one passes.
- **The boot log held up the game:** each line went to klog from the thread that wrote it, and `sceKernelDebugOutText` returns only after about 43 microseconds a character (100,000 pairs of lines in the console's logs: 3 ms for 50 to 99 characters,
  38 to 42 ms for 900). In the log of one start, 16.9 of the 35 s from Play to the first picture were that. klog now has a thread of its own, and gets no lines while a game runs, but for one that says so. The file has them all, as before. Test runs with
  the launch arguments keep klog in the game.
- **Functions are compiled before the game reaches them:** up to 41,862 functions waited for the recompiler in the first 30 s of a game on the console, and run in the interpreter until they have their code. The second and third recompiler
  threads now also take the functions of all loaded modules (where a `bl` leads to, and addresses in the data and in `lis` pairs), whenever nothing the game reached is waiting. Ones over 32 KiB are left out: one took 9.5 s, which leaving the game would have waited for.
  Measured on the PC with a 37 MB executable, up to the same point: the game asked for 10,822 functions before, 875 with it, once all are compiled (30.2 s of work on two threads). No picture rate is claimed: that needs a console run.

## 2026-12-26 — Console run of build 01f1ed54: the crash at the same scene is gone

The log of the session before the one that froze (started 05:04 UTC, multi-core mode, 3840x2160, CPU Profiler off).

- **The game that ended at the same scene (PS5_Mesa 0037):** the six logs of it kept here end 61 to 78 s after Play. This time it ran 386 s and was ended with Return to Library. It made the last shaders of the crashed run at 89 s and played on
  for 298 s after them. No report of a crash in the log.
- **The large game at 4K:** 669 s of play. The full minutes after the first: 57.88, 59.12, 58.53, 59.68, 59.67, 59.81, 59.81, 59.80, 59.79, 59.64 pictures a second, the pace 59.94. The last six have 3 to 16 late pictures a minute and no `slow:` line.
  One Wii U core was 80 to 99% busy. Not the same walk as in earlier runs, and the profiler was on in the last one: no gain is counted from it.

## 2026-12-26 — A game that stopped for good, and took the way back to the library with it (PC-tested; not run on the console yet)

The console test of build 01f1ed54: a game in Cemu's single-core mode, with its community 60 FPS patch, stopped after two minutes, and Return to Library never came back.

**What the log proves.** In single-core mode one host thread runs all three of the Wii U's cores and changes from one game thread to the next only at the end of a time slice. At 136 s that thread went into a game thread and never ended the slice:
fully busy, no more pictures, while the GPU's thread went on. The title's end then waited for that core without a limit. The log does not say which code the core was in, so which of the loops below it was is not known.

**What could do it.** Read in the code, then made to happen on the PC with the build the console had. Each of the first three froze it in the same way, the title's end included:

- a loop in recompiled code whose only way back is a jump through CTR, a switch whose case lies before the loop's start. The recompiler looks at the time slice at a branch backwards and after a library call, and such a loop has neither. The same with a return (BLR);
- releasing a spin lock the thread does not hold: Cemu waited in the library function until the lock was the thread's, for ever;
- a wait for `AXUserBegin` while the sound thread is in the middle of a frame did not freeze, but each failed try gave the thread more time than it took. In ten runs on the PC every wait took over 2 ms (2.8 to 4.8 ms on average on an idle PC); now 10 of 10,061 do, all in runs beside others (0.25 ms on average).

**Fixed.**

- Jumps through CTR look at the time slice. Measured on the PC with 20 million switches: no difference beyond the spread. A look at each return as well made calls of a tiny function up to 9 percent slower, so returns are left to the next point.
- A core that is in one time slice for three seconds is written to the log: where it is, its thread, the callers and the instructions. When that is recompiled code, the function is compiled again with a look at each jump, returns too, and the game goes on.
- The title's end takes a stuck core out of recompiled code after two seconds. In a library function it cannot; after twelve seconds the log is written and the shell closes the app, instead of a black screen until the console is switched off.
- Releasing a lock that is not the thread's does nothing and is logged once. `AXUserBegin` and `AXUserEnd` change the time slice only when they succeed. Two library functions that stopped a core on purpose (a wrong use of the file system, the return from a system app) stop only their thread.
- **Test:** `loops` in the host tests (TESTING §2.5), on both PC presets.

## 2026-12-26 — The crash found: a draw that read its indices before they were written (PC-tested; not run on the console yet)

The console test of build 7b1079b6: the same game ends at the same scene, and this time the log names the shader and the buffer.

**What crashed.** The console cannot run every geometry shader, so the driver runs them as compute: passes that write the vertices and the indices, then a draw with those indices. Cemu draws the Wii U's rectangles with such a shader.

- The shader at the fault's program counter is the driver's own, the vertex shader of that last draw. The last entry's "it reads vertices or an indexed uniform block" was wrong.
- The fault's address is that of an index value of 0x3F800000, which is 1.0, a vertex position. Counted back from there, the vertices begin 0x1000 into the 64 MiB buffer the driver keeps
  for these passes, whose address the log has. The two older crashes give -1.0 and two places like it.
- So the draw used what lay in the buffer before its indices were written.

**Why.** The driver waited for the compute passes on the command processor's second half (the micro engine) only. The first half (the prefetch parser) reads a draw's indices and runs ahead of it. RADV holds it back for every application that
writes indices on the GPU; the driver's code for these geometry shaders did not. As a rule the buffer still held the same draw's indices of the picture before, which are right, so nothing showed. When a scene's first draws changed,
other values lay there.

- **Fixed (`ps5/patches/PS5_Mesa/0037`):** the prefetch parser waits as well, before such a draw and before the passes and draws whose counts the GPU wrote.
- **Test:** `ps5/tests/driver/run-index-wait-test.sh` records such draws in four ways (direct, indexed, primitive restart, indirect) and reads the driver's command stream. Of 48 packets that take what a compute pass wrote, 48 could run ahead
  of the pass before, and none does now. A PC has no such GPU: that the game runs on is for the console to show.
- Every game that draws rectangles takes this path, so single wrong or missing rectangles elsewhere can have had the same cause.

**The demanding game at 4K**, the same log: 58.2 and 58.8 pictures a second over 60 and 51 s, where the two builds before had 50.2 and 52.6 (43 and 57 s; the same setting, not the same walk). It is not a steady 60 yet: the usual picture takes
16.9 ms of the 16.7 there are, one of the emulated Wii U's processors is busy 98 to 99% of the time, the GPU thread 65 to 69% and the GPU 71 to 72%. The next gain has to come from the emulated processor.
A game's first half minute is still uneven (52 late pictures, 35 of them waiting for the game's own commands).

## 2026-12-26 — The log a GPU crash needs; passes that draw on; earlier read-backs (PC-tested; not run on the console yet)

The console test of build 4027e2e7: the same game still ends at the same scene, so the last entry's moment without memory was not the cause, or not the only one. The demanding game is still below
60 pictures a second at 4K.

**The crash is not fixed.** What its two console logs say, and what I had wrong:

- One wave of one vertex shader faults, at user priority 3, which only vertex shaders of the game's kind have. It reads vertices or an indexed uniform block (wrong: see the entry above). 56 of the 97 vertex shaders I could compile have such a
  read at the place in the code, so the logs so far cannot name it.
- Both logs end the same way at 720p and at 4K: draws skipped while their pipelines compile, the game's first BC2 texture, the fault.
- 0033's block did not reach that address: it ended 32 MiB past the highest buffer. 0034's 6 GiB does.
- Ruled out: miscompiled code in the driver's own shaders, scratch memory, the layout of the render targets, an index below zero, and the overlay's vertex buffer.
- **Added (`ps5/patches/PS5_Mesa/0035`):** the boot log says where each shader is before the GPU runs it, every buffer of 32 MiB and more made and given back, and each place the readable block could not be put.
  With the address and the program counter from the console's log, the next crash names its shader and the buffer it left.
- **Changed:** the boot log's lines are in its file after a tenth of a second, not a second, and the driver's at once. The system ends a title for a GPU fault without asking it, and what was not written was lost.

**Faster passes.** These are for the demanding game; none of it is measured on the console.

- **Passes that draw on (`ps5/patches/PS5_Mesa/0036`):** a pass that only goes on in the targets of the one before no longer waits for it and empties no cache. Twenty pictures of 60 passes: 219 cache flushes
  instead of 1,419, 90 emptied second-level caches instead of 1,289 (counted in the command stream on the PC). It relies on the render backends keeping the order of draws across passes, as they do inside one. Mesa's OpenGL driver
  relies on it for depth; for colour with these targets it is not proven on this console. Debug > Graphics Driver Test has "Wait Between Render Passes" to put the waits back.
- **Read-backs begin at the next draw**, not five draws later, when the game has left the texture. `GX2DrawDone()` with six full-screen draws after it: 14.4 ms before, 4.1 ms now (median of five alternating runs, the PC's software renderer).
- My estimate for the console is 0.8 to 1.8 ms a picture. That is not enough for a steady 60: in the logged session the game's own processor work took 17.3 ms in one picture, more than the 16.7 there are.
- **Fixed on the way:** Cemu's overlay binds its own vertex and index buffers, and what the renderer remembered as bound was still the game's. A game that drew on before the submit could draw from the overlay's.
- **New in the log:** the `[gpu]` line counts passes into the same targets and uploads.
- Tests: `gfx passes and readbacks` (fails on the last build, passes now); `boot log` for the tenth of a second.

## 2026-12-25 — The same crash again: a moment without memory (PC-tested; not run on the console yet)

The console tests of build 53c9ca2f: the same game ended the title twice more, 22 s and 11 s into the scene instead of 4 s. The console log of the last one names `0x40e6a01000`.

- **What the addresses say:** the fault before my first change was `0x40dea01000`, exactly 128 MiB lower, and 128 MiB is one of Cemu's texture chunks. The last line before the new
  fault is a texture in a format the game had not used before.
- **What was wrong with the first change:** the driver unmapped the readable block and only then mapped a new buffer in its place, and mapped it again only after a buffer that is
  given back was unmapped. In between, the range had nothing: 128 MiB of it for a texture chunk. A read there still ended the title.
- **Measured (PC, `ps5/tests/driver`):** two threads read the region's first 2 GiB without a pause while buffers come and go. Before: 218,215 of 16.7 million reads faulted. Now: 0
  of 19.6 million.
- **Changed (`ps5/patches/PS5_Mesa/0034`):** each mapping replaces the other in one step. The block also stands at the region's first 6 GiB wherever no buffer is, and buffers of
  32 MiB and more are in the boot log with their addresses.
- **Fixed on the way (Cemu):** a uniform block was given to the GPU with the whole buffer's size, counted from where the block starts, so its size check ended past the buffer. It
  has 64 KiB now, a block's most, and the buffer has room for a block at its end. It is not the crash's cause: 95 of the game's 121 vertex shaders index a block, and all limit the
  index to -256 to 255.
- **New in the log:** `[range]`, a vertex buffer or a uniform block that starts past the buffer (its start is used) and a texture view of more than the texture has.
  `GX2SetLineWidth` is one line a game; it was 120 a second in this one.
- **Not known yet:** whether that moment was this crash (it fits; the console decides), and which of the game's reads leaves its buffer. Looked at and right: indexed registers (the game has none), the lookup of buffer ranges, the freeing of textures, descriptor sets and
  driver memory.
- **The name on the console's home screen** is "Cemu PS5", and the title has the two pictures the console shows: behind it when it is selected (`ps5/sce_sys/pic0.dds`) and while it
  loads (`pic1.dds`). `ps5/tools/make-title-art.py` draws them in the logo's look; where things stand and the compression are Crux2's, the compression after PS5_RetroArch's.

## 2026-12-25 — The rest of seven system libraries; the start message; Full sync at GX2DrawDone() (PC-tested; not run on the console yet)

Titles that no log of mine has shown yet may call any function of the libraries they expect, so all of them are there now, not only those I had seen called.

- **Added:** every function Cemu lacked in `snd_user`, `snduser2`, `nsyskbd`, `swkbd`, `erreula`, `drmapp` and `nn_sl`: the mixer (`MIX*`), articulators (`AXART*`) and sound
  pipeline (`SP*`); chorus, flanger, pitch shift, compressor, overdrive, the multi-channel, Dolby Pro Logic II and I3DL2 effects; the MIDI synthesizer and sequencer
  (`SYN*`, `SEQ*`); the key code and keyboard calls; the quick start library. Of the sound core: `AXSetVoicePriority`, `AXSetVoiceMixerSelect`, `AXSetVoiceItdOn`,
  `AXSetVoiceItdTarget` and `AXSetVoiceRmtOn`.
- The code is mine, written after studying what the console's libraries do and checked by making the same calls to both in the PC test host: the mixer, articulators and MIDI give the same values
  (22,818 of 22,820 lines for the mixer and articulators); of the effects' blocks 3,934 of 4,061 are within 1/10,000 of the peak; keyboard and quick start are the same but for values the
  originals leave undefined.
- **Fixed in Cemu:** some mixer results; `AXFXMultiChReverb*`, which was empty; the default hook that frees an effect's memory, which never went back to the title; the error dialog said "left" for the right
  button and "right" for the left; `drmapp`'s questions about the Home and Power buttons answer 0, as the console's do.
- **Only a safe answer:** services that are gone (notifications, preferential titles) give empty lists, Mii pictures are blank, and other countries' keyboard layouts are not there. A delay between the ears is
  kept but not heard: how the sound processor moves to it isn't known well enough. `drmapp`'s start could not be compared; the original stops in the test host.
- **Added:** Cemu's option Full sync at GX2DrawDone(), in Settings and for each game, on by default. Cemu forces it with Vulkan, so its own switch did nothing. In the demanding game the
  console waits about 3.6 ms of a 21 ms picture there, for three small read-backs behind the heaviest passes. Off, such results come some pictures later: faster, less accurate.
- **Changed:** who plays and with which controller is said at a game's start by a card in the theme's look, after the loading screen has gone; the word "default" for a controller without a profile name
  is gone. Cemu's other notifications have the theme's colours.
- Tests: `libraries`, 44 scripts of calls; `gfx readback late`; the new option in `settings live`. The test of a pause begins at the first picture: on a busy PC it could pause before it and find a black one.

## 2026-12-25 — A shader's read of an address with no memory no longer ends the title (PC-tested; not run on the console yet)

The console test of build 69e18903: one game ended the title twice, at 88 s and at about 70 s, at the same place. The console's log names it: a shader read address
`0x40dea01000`, where nothing is mapped (`GPU_FAULT_PAGE_FAULT_ASYNC`). It has nothing to do with the build's change to the interpreter.

- **Changed (`ps5/patches/PS5_Mesa/0033`):** the driver's free addresses, up to 32 MiB past its highest buffer, are a block of memory that can be read, where they were nothing. On
  Linux such a read gives zeroes and the program goes on. Buffers go where they did, and no shader is compiled again.
- **Not known yet:** which read it is. Uniform buffers (the GPU checks their size), texture memory (never given back while a game runs) and the
  upload buffers (given back only after the GPU) look right in the code. What the shader reads there is not the game's data, so something may be drawn wrong at that place.
- Between a buffer's end and the block's return, some microseconds, an address is still without memory.
- Test: the driver's memory code against a model of the console's memory calls: reads past, before and after buffers, another's mapping left alone, four threads.

## 2026-12-25 — M9: tasks that had their function compiled again and again (PC-tested; not run on the console yet)

The console test of build a9e6af67, three games in one session of 11 minutes: no crash. The demanding game at 3840x2160: 54.8, 52.2 and 55.6 pictures a second over three
minutes (54.7, 53.3 and 50.4 before); its largest function took one compile, not three. The game with the long loading: 53.2 in its first 52 s (43.0 before), 20 s
of them slow (28 before). But two of its functions were still compiled about 25 times each, from places a few instructions apart.

- **Fixed:** a function that the system calls for the game (a task of a task queue, a callback) runs on the interpreter until it is compiled. Each of its time slices began with an
  order to compile it from the instruction the last slice had ended at: the whole function again, for an entry point nobody reaches twice. Only its start is ordered now.
- **Changed:** the interpreter goes on in the recompiled code after a branch inside a function, once there is some. A loop without calls stayed on the interpreter until it ended.
- On the PC, a task with one large loop: three compiles and 3.1 s of compiling before, one and 0.4 s now; the task took 1.6 s, not 3.0, with the same result. That the console's
  two functions are such tasks is inferred from the places they were compiled from.
- **Added:** `[gpu] one picture's` names the read-backs and queries in each submission. In the demanding game the GPU thread waits about 2.5 ms a picture for the GPU's last
  submission in `GX2DrawDone`, and it is not known yet for which result.

## 2026-12-25 — Library functions that games call and Cemu lacked (PC-tested; not run on the console yet)

The boot logs name each library function a title calls that Cemu does not have. I counted them over all my console runs: 233 functions. For most of them the
answer Cemu gave, 0, was right, but each call made a line of text and looked it up behind a lock.

- **Added:** the sound effects `AXFXReverbHi`, `AXFXReverbStd` and `AXFXDelay` with their `Exp` forms, in `snd_user` and `snduser2`. The reverbs were empty functions, the delay was
  missing: a game that sends sound to them had no echo or reverb. One of my games uses two of them. The code is mine, after the usual design of such effects; the delay lengths,
  gains and limits were measured by sending clicks and noise through the console's library in the PC test host. Each recorded run gives the same samples for the delays,
  and at most 1 of 2^31 different for the reverbs.
- A reverb tail that fades for half a minute ended in numbers so small that a PC took 230 us for each block of 3 ms, not 4. They are zero now; the test checks it.
- **Added:** about 120 functions with nothing to do in Cemu are known now, so a call costs no more than any other. In the PC test a million such calls take 17 ms, not 48.
- **Fixed:** the constructors of twelve classes (`nn_olv`, `nn_ec`, `nn_boss`, `nn_nim`) gave 0 back, not their object. `H264DECFlush` gives out the frames still decoding, as
  `H264DECEnd` does. `GX2GetTVGamma`, `GX2GetDRCGamma`, `OSGetMapVirtAddrRange`, `AXGetDRCVSMode` and `nn::fp::GetBlackList` left their result unset. `GX2RInvalidateMemory` tells the buffer cache that the title changed the memory, as
  `GX2RInvalidateBuffer` does; before, the GPU could draw with the old content.
- **Fixed:** the effects that are still missing silence each channel, not the first one alone.
- **Not done:** wide lines, alpha to mask, tessellation and the volume of a sound device are not applied. The log says so when a title asks for them. The effects for more channels
  (`AXFXMultiCh*`, `*Dpl2`), chorus and the articulators (`AXART*`) are still missing: none of my games asked for them. `OSGetDataPhysAddrRange` is
  missing because I have not measured what the console gives. Most of the other functions the logs name were called once, by the Wii U's own system apps.
- Tests: `ps5/tests/axfx` (clicks through each effect, against the measured answers).

## 2026-12-25 — M9: functions with switches compiled once, and color buffers that get their compression back (PC-tested; not run on the console yet)

The console test of build 0a092fb3, three games in one session, about 13 minutes: no crash. The game that crashed before ran 220 s at about 30, its pace.
The start-up sound played in all three. The demanding game at 3840x2160: 54.7, 53.3 and 50.4 pictures a second over three minutes. Its
GPU thread works about 11 ms a picture; then it waits for the game's main core, and after that 1.3 to 3.7 ms for the GPU in `GX2DrawDone`.

- **Fixed:** a function with a switch was compiled whole again for each case, as the game first reached it. One function was compiled at least 25 times in that session,
  often by all three threads at once. The recompiler now finds the function's jump tables and compiles all cases in one go, takes along what else is queued of the same
  code, and doesn't start on code another thread is at. A made-up function with 256 cases that run into each other, on the PC over 30 s: 289
  functions and 54.8 s of work before, 107 functions and 1.0 s now, the same result as in the interpreter. That the console's function is of
  this kind is inferred; the log now names the address each compile was for.
- **Changed:** a color buffer that a draw read and wrote is compressed again after 30 pictures without such a draw; if it soon has one again, the next return takes twice as
  long. Before, it needed a clear or a copy, which the main buffers of the demanding game never get: five of them, all at 4K, stayed uncompressed. The gain is the console's to say.
- **Changed:** the range of a vertex or uniform buffer is looked up in a table of the last ones before the search tree (3.3 % of the GPU thread's samples), and each Wii U core's
  record of library calls has cache lines of its own.
- **Not done:** submitting earlier, whenever the GPU has nothing to do. Replayed with the times of seven pictures from the log, it saves 0.3 ms a picture at best.
- **Added:** `[gpu] one picture` tells a wait before a target is read from one before it is written again, and counts the draws that read what they write.
- Tests: `target=4` and `5` in the graphics test (the buffer is compressed again, and the picture is the same as without the draw that reads it).

## 2026-12-25 — M9: a crash in copies to 3D textures, functions that took seconds to compile, start-up sounds (PC-tested; console run in the entry above)

The console test of build 0261c61f, one session of several games, then one start more: one game stopped Cemu 31 s after its start, both times. The demanding game
of the entries below: 52.5 to 53.6 pictures a second at 3840x2160, as before. The compiled functions' queue empties sooner there (none waiting 58 s after its start), but another game had 1714 waiting two minutes after its start: single functions took up to 12 s, and in
one half minute the three threads finished 96 functions.

- **Fixed:** `GX2CopySurface` into a 3D or 1D texture that the game had not used yet stopped Cemu (an assertion: the copy's target was made as a 3D texture,
  and the 2D view of a slice can't be of one). The target is a 2D texture now, as upstream makes it for cube maps, and the game's 3D texture takes the slices over
  when it is used. That the crash was of this kind is inferred from the crash report's functions; the same copy crashes the build before on the PC in the same place.
- **Fixed:** functions with thousands of branches took the recompiler seconds. In that half minute 81 % of the time was one step of its register allocator, which went over all
  the segments before a function's common exit again for each branch to it, and over the whole rest of a function from each entry point. It now leaves out what can't
  change anything. Three made-up functions of 24, 95 and 239 KB on the PC: 0.74, 5.2 and 35.8 s before; the longest 0.55 to 0.64 s now, the others below 0.2 s
  (1.4 and 0.6 s with two more runs beside it). The live ranges it finds are the
  same for every function compared (these three, and the CPU test's and the system's), and the program with
  the three prints the same result as before and as in the interpreter.
- **Added:** the title's own start-up sound (`meta/bootSound.btsnd`) plays while the game loads and fades out as it begins: Settings > Audio > Enable intro
  sound, on by default (off in Cemu). It stops with the title, so the next one in the same session has its own.
- **Added:** the boot log names a function that takes 0.2 s or more to compile, and says once in 1200 pictures in which order a picture was made: the GPU thread's waits
  and how busy the Wii U's cores were in them, each submission, and when the GPU ran it (`[gpu] one picture's ...`). At 4K the GPU has nothing to do for about 5 of 19 ms; this says where.
- Tests: `volume=1` in the graphics test (five copies into a 3D and a 1D texture, then drawn), the start-up sound in the loading test and its setting in the live settings test.

## 2026-12-25 — M9: the first minutes of a game, and color buffers that stay compressed (PC-tested; not run on the console yet)

The console test of build 9d11e729, nine starts of seven games in one session, FSR1, 120 Hz: no crash, every game returned to the library. The demanding game of
the entries below: 52 to 54 pictures a second at 3840x2160, so compressed color buffers gained nothing there; 58.5, then 59.7 at 3200x1800 with FSR1. Its
main color buffers lost their compression: a draw reads what it writes, and they stayed in the feedback loop layout for good. The GPU's picture there: about 300 render
passes, 10 to 11 ms in them, 17.7 to 19.5 ms from the first to the last. Four other games held 59.7 to 59.9, two of them only after one to two minutes.

- **Found:** in those first minutes the recompiler's one thread worked 64 to 100 % of the time, while the interpreter ran what was not compiled yet.
- **Changed:** the recompiler compiles on three threads. The two more run behind the game's own. What functions of the register allocator shared is now
  each compile's own. The boot log says every 30 s what was compiled and how many functions waited (`[recompiler]`).
- **Fixed:** a function whose code was changed while it was compiled stayed on the interpreter for the rest of the game. It is compiled again.
- **Fixed:** the records and the code of compiled functions were never freed; now they are at the end of a game. The heap keeps 1.4 GiB mapped after nine starts with 0.3 GiB
  in use; it is used again by the next game (never more than 1.7 GiB in the session), so that stays as it is.
- **Changed:** a buffer in the feedback loop layout goes back to the compressed one at its next clear or copy, until a draw reads and writes it again. Before, each clear and
  copy was followed by a decompression. In the test scene of that kind (1280x720, 30 pictures) 391 draws have the compression on, 14 before; the pictures are the same.
- **Changed:** descriptor sets and render passes of both layouts are kept, not made anew at each change.
- **Added:** `[gpu] one picture` also says what the time between the passes went to: decompressions, copies, clears, submits, or barriers alone.
- Tests: the CPU test 12 times in the two recompiler modes, 87 of 87 results each time; the color and depth buffer tests with the validation layer.

## 2026-12-25 — M9: compressed color buffers, early submits taken out, and the way into a game (PC-tested; not run on the console yet)

The console test of build e30186db, the same game, FSR1, 120 Hz: 50.9 and 48.3 pictures a second at 3840x2160 where 70ebc115 had 53.4 to
56.6; at 3200x1800 with FSR1 59.45 to 59.95 over each of five minutes, 0 to 12 late pictures a minute.

- **Removed:** the early submits of e30186db (draws sent as soon as the GPU had finished all it was given). They made 4K slower: 33 to 40 more
  submits a picture raised the GPU thread's own work from about 11.5 to 14.7 ms a picture.
- **Changed:** a color buffer of more than 512x512 pixels is now in a layout the driver compresses (DCC), and names the one format its views have. Cemu
  keeps every color buffer in the feedback loop layout and names no format, and RADV compresses in neither case. A buffer that a draw both reads
  and writes goes to the feedback loop layout for good, as a depth buffer does; the boot log names it (`[color] ... uncompressed from now on`).
  On the PC the command stream of the port's driver has the compression on for 265 of the 334 draws to 1280x720 targets in the 3D test
  scene (24 pictures), none before; the pictures are the same. The gain at 4K is not known before the console run.
- **Added:** the boot log says once in 1200 pictures what the GPU did in one: the render passes, their time by size and format, and the time
  between them (`[gpu] one picture`).
- **Added:** the way into a game. The Starting screen comes up over the launcher and goes out to black; the loading screen fades in; once all is loaded
  the game's picture grows to the whole screen and goes over into the game's first picture. With Reduced motion it fades instead of growing.
  It takes 0.55 s before the game is mounted and 0.85 s after loading. The display is still black for some seconds between the two screens, while the
  launcher's renderer has ended and the title is mounted.

## 2026-12-25 — Parts of the port written anew (PC-tested; not run on the console yet)

- **Changed:** these parts are written anew: the fiber switch, the memory mapper (each unit of 64 KiB keeps the state of its four pages), the
  thunks from the recompiler to the host, the sound output, the DualSense for Cemu's input, the check of stored fetch shaders, the limits
  of copies and readbacks, the descriptor pools, the reasons a title is not in the library, the folders of a title in any case, a
  socket without SIGPIPE and a keys.txt that is never replaced. They do what they did. A fiber switch takes 21 ns, as before.
- **Changed:** the first draw of a sequence that is left out: the next one sets the state up as the first does, where Cemu's assertion
  had been taken away before.
- **Changed:** the wait for the GPU is one patch (`PS5_Mesa/0005`). The driver's source is the same to the byte (tree `85f7c5e266a9`).
- **Changed:** `build-radv.sh` keeps the shader cache key by a checksum of the sources shaders come out of (`ps5/patches/SHADER_SOURCES`), which any
  machine can compute, no longer by a comparison with an older tree.
- Tests: copies against a count of the texels, the descriptor pools against a Vulkan that counts, stored fetch shaders with every cut
  (`copy_limits_test`, `descriptor_pools_test`, `stored_shader_test`).

## 2026-12-25 — M9: 4K, pipelines that came back, a new shader-loading screen (PC-tested; not run on the console yet)

A run of build a55e9cf5 on the console, one game twice in one session: 54.20 pictures a second over 30 s at 3840x2160 (community
patch; the pace is 59.94), 59.88 at 1920x1080. At 4K the GPU thread waited for the GPU 16 % of the time, all of it in `GX2DrawDone`,
3.0 ms a picture; at 1080p not at all. In the game 69 pipelines were compiled in the first run and 12 in the second. The build before
this one is in the entry below; that run is its console test: it starts, returns to the library and starts the game again.

- **Changed:** depth buffers are compressed on the GPU again. With `VK_EXT_attachment_feedback_loop_layout` Cemu keeps every texture in the
  feedback loop layout, where RADV turns depth compression off. A depth buffer is now in the general layout, where RADV keeps it compressed.
  Draws that read it in a shader and don't write it get render passes of their own (`VK_EXT_load_store_op_none`: not stored). A draw that reads
  the depth buffer it writes moves that texture to the feedback loop layout for good; the log says so (`[depth] ... uncompressed from now on`).
  Measured on the PC, Cemu's renderer on the driver's PS5 code, from the words it gives the GPU (`scene=depth`, `scene=3d`, 40 pictures):
  every draw with a depth buffer had compression off before (161 of 162 and 121 of 122), none has it now. The gain is the console's to say.
- **Changed:** a wait for the GPU ends sooner after the GPU does (`PS5_Mesa/0005`). After 1.5 ms it slept a millisecond at a
  time; now each sleep is a sixteenth of the time waited so far, less what the system's sleeps last too long. Simulated on the PC with
  sleeps that last up to 1 ms too long: a 3 ms wait ends about 0.1 ms late.
- **Changed:** after a wait for all of the GPU's work, the next three command buffers go out after 40, 80 and 160 draws, not 300.
- **Fixed:** pipelines a game uses with other vertex offsets were never prepared. Cemu stores one vertex layout for each vertex shader, so they were
  compiled in the game again after every driver change (33 of the 69 above). They are in a second file now (`*_vkpipeline_offsets.bin`), and the
  start prepares them too. A game has to be played once with this build before they are there.
- **Fixed:** the "compiling pipelines" message counted pipelines that were only read from the driver's own cache (0.08 ms each).
- **Changed:** the driver's shader cache key is kept while a driver change can't change a shader (`ps5/patches/SHADER_BUILD_ID`,
  checked by `ps5/tools/build-radv.sh`), so this build doesn't compile every stored pipeline again.
- **Added:** the shader-loading screen in the Wii U Menu's look, in all eight colors (`frontend/LoadingScreen.cpp`, FRONTEND.md).
- **Added:** the boot log's `perf:` lines say how busy the GPU is.
- Tests: a depth scene in the graphics test, whose reference pictures were made with the build before this one: 0 of 921600 pixels
  differ, on both PC hosts, with and without a draw that reads what it writes; Khronos' synchronization validation is silent. The stored
  pipelines with other vertex offsets, and the loading screen in the running emulator (`ps5/tests/guest/run-loading-test.py`).

## 2026-12-25 — M9: what the console's profile showed

A run of build cd6ea8c6 with the CPU Profiler on, a large open-world game with its 60 FPS patch: 57.97 pictures a second over a
minute at 1920x1080, 52.09 at 3840x2160. The busiest Wii U core was 99 to 100 % busy, the GPU thread 83 to 88 % (1080p).

- **Changed:** submissions to the GPU are handed over by a thread of the driver's own (`PS5_Mesa/0031`). The call held the GPU
  thread for 27 to 31 % of its samples at 1080p and 7 to 15 % at 4K. The profiler has the thread as "driver submit".
  On the PC, Cemu's renderer on the driver's PS5 code, whose submissions were made to take 3 ms (600 draws, 150 pictures, 3 runs each
  in turn): the GPU thread 87 to 91 % busy without the thread, 59 to 60 % with it; every scene of the graphics test ends well both ways,
  and a check in the model that submissions keep their order never failed. No picture: nothing executes them there.
- **Changed:** a core that finds the scheduler lock taken watches it for up to 10 us before it sleeps in the kernel. The lock was
  10 to 12 % of the busiest core. On the PC, three threads that hold it for 0.3 us between 1.0 to 1.6 us of work: 825,000 rounds a second
  before, 1,357,000 after (3 runs of 3 s each, within 1 %), 1.8 s of system time before, under 0.1 s after.
- **Changed:** core 1's idle loop looks at the sound output and the alarms every 5 us instead of at every turn; each look took the guest clock's
  lock, whose spinning was most of `PPCTimer_getFromRDTSC` (4 % of core 2, 6 % of core 1).
- **Changed:** cores 0 and 2 look for new work for up to 100 us before they sleep.
- **Changed:** two thread_local reads fewer at each scheduler lock, one fewer at each library call (each is a call on the console).
- **Changed:** Mesa main 80b500ce9667 merged (`0032`).
- **Fixed:** the boot log said a game's saves were "(not present)" when they were there; it says which session (date and build) the
  one before was; a community patch's shaders for the Mac are not read, whose presets it complained about.
- The game's timing is the same: no setting, cycle count or clock changed. The console's figures decide what stays (TESTING 5.46).

## 2026-12-24 — One look, eight colors (PC-tested; not run on the console yet)

- **Changed:** the Wii U Menu's look is the only one. General › Theme picks its color: White (the default), Dark, Blue, Green,
  Orange, Red, Pink or Purple, on every screen, the In-Game Menu and both keyboards.
- **Removed:** the Cemu, Acrylic and Pill themes with the header, tabs, Home, Settings and In-Game Menu only they used, and
  Nunito, their font. A `settings.xml` that names one of them gives White; Wii U Menu Dark is Dark, as chosen.
- **Fixed:** Animated Logo did nothing in the Wii U Menu's look: Home's logo has the glow now.
- **Fixed:** the line over the game's name in the In-Game Menu was too faint on the light background.
- **Changed:** the banner on About and the splash is in the style of Home's logo: the dark tile, the blue outline, white letters.
- **Test:** the preview's walk through every screen in all eight; what older settings give.

## 2026-12-24 — Settings without lone and dead rows (PC-tested; not run on the console yet)

- **Changed:** Settings has six categories instead of ten: General, Graphics, Audio, Controls, Folders, Debug. CPU (one setting),
  Account (one row to open) and the community patches' download are in General; In-Game Menu Button is in Controls.
- **Removed:** the rows that could not be changed (System, Emulation, the lists of buttons in Controls, the counts in Account), and
  "Look for games again" from a single game's options: it is in the main menu. Nothing that can be set is gone, and no key changed.
- **Changed:** a row is shown only while it does something, in Settings, Game Settings and the In-Game Menu alike (FRONTEND,
  "The categories"). Input settings in Game Settings comes with Own Controllers.
- **Changed:** removing a game path, a share or a community patch folder asks for a second press of Square.
- **Fixed:** Folders' rows repeated buttons the hint bar shows, and the hint bar offered Remove and Choose on rows without either; a
  message of one page was still shown on the next; the file browser had a row that did nothing.
- **Test:** the preview's walk through all of it, in every theme.

## 2026-12-24 — The corner's Back and the hint bar (PC-tested; not run on the console yet)

- **Changed:** the dark corner at the lower left shows an arrow to the left beside the Circle button. The cross it had read as the
  pad's Cross button. In Settings it says "Back" on the row of categories too, not "Quit".
- **Removed:** "Menu (In Game)" and "GamePad Touch (In Game)" from the launcher's hint bar, in every theme: neither does anything
  there.

## 2026-12-24 — Signs and other scripts in the games' names (PC-tested; not run on the console yet)

- **Fixed:** the trade mark sign in a game's name was shown as "?". The interface's fonts were made with the European letters and
  punctuation only; they have the trade mark sign, superscripts and currencies now, in every theme and in the In-Game Menu.
- Any other character of the library's names and publishers (a Japanese name) is added when the launcher starts, from Cemu's own
  stand-in for the Wii U's font (`resources/sharedFonts/CafeStd.ttf`) where the interface's has none. A game found for the first
  time with a character no other name has shows it from the next time the launcher starts.
- The font texture stays 4096x8192 at 2160p. **Test:** the preview's two names with such characters, looked up in every font.

## 2026-12-24 — A title started by another title (PC-tested; not run on the console yet)

- **Console run of build `330e81d0`:** a game started from inside the Wii U Menu stopped Cemu (a null pointer at the GPU thread's
  start). Cemu starts the second title in place and its window makes a new renderer; here nothing made one.
- **Fixed:** the session ends as at Return to Library and the title asked for starts as every game does, with its own settings,
  patches and renderer (`CemuPS5_TitleStartsTitle`, `GuestRun`). A game that starts itself again goes the same way.
- A game started so without arguments keeps those of its own `cos.xml`; Cemu starts it with none.
- **Test:** `run-gfx-test.py`, a first run ending by `starts-title`: the 3D scene asks to be started again with its arguments, and the
  next run gives the reference picture. The build before crashes there.
- The same run shows the original fonts and the libraries of `cafeLibs` loaded, and the driver's recorder at priority 690.

## 2026-12-24 — M9: the graphics driver on a thread of its own (PC-measured; not run on the console yet)

- **Fixed:** a game that lists a folder gets the names in order, as the Wii U gives them. From a network share or a folder
  the port gave them in the order of the server or the disk, and a game that took the first entry crashed at its start.
- **RADV's threaded recording is on** (`RADV_THREADED_RECORDING=1`, PS5_Mesa's `radv_threaded_layer.c`, Crux2's default): the
  GPU thread, busy 75 to 98 % in the console's logs, queues Vulkan commands and the driver's recorder writes them. The
  recorder runs on processors 8 to 12 at priority 690, before the compiles, never on the GPU thread's core, and is in
  the CPU Profiler as "graphics driver". Debug > Graphics Driver Test > No Threaded Recording turns it off for a comparison.
- **The same commands reach the GPU:** `ps5/tests/guest/driver-recording.py check` compares the command streams of four scenes
  (up to 6346 draws), off against on: only the memory addresses of shaders differ, each the same way everywhere.
- **Measured on the PC** (`driver-recording.py time`: 9000 draws a picture, RADV without a GPU, Clang with the console's flags, the
  GPU thread alone on a core, three runs each, interleaved): 29.59 ms of the GPU thread a picture off (29.3 to 32.0), 28.51 ms on
  (28.1 to 30.1). The gain is 4 % and the runs overlap, so the console decides (TESTING §5.44). The driver's part of the GPU
  thread's time falls from about 30 % to 17 %.
- **The clock** is read less often for a draw (textures' last use, in ms, needs no exact one). No gain measured on the PC; on the PS5
  a read is a call that threads compete for (Crux2's profile).
- **Tried and not kept,** no gain beyond the spread on the same scene: another index buffer allocator (29.29 ms against
  29.71) and profile-guided optimization (29.72 against 29.71, trained on the other test scenes).

## 2026-12-24 — Phone GamePad (PC-tested; works on the console)

- **New:** the GamePad's screen in a phone's browser, the phone's touch screen as the GamePad's (FRONTEND, Phone GamePad). Settings,
  Controls and the In-Game Menu; off by default. The console steps are TESTING §5.43.
- **Measured on the PC** (lavapipe, a 3D scene with a GamePad picture, the title streaming 20 MiB/s of its files; 8 s each):

  | | Frames a second | 99 % of frames within |
  |---|---|---|
  | alone | 60.18 | 16.8 ms |
  | phone | 60.05 | 19.1 ms |
  | from a network share | 60.24 | 16.9 ms |
  | phone and share | 60.16 | 17.8 ms |

  The phone got 60 pictures a second of 32 KiB, 15.5 Mbit/s, shown after 1 to 2 ms; the GPU thread was busy 75 % of the time
  instead of 69 %. With both on one line of 200 Mbit/s and 2 ms: 60.09 a second, pictures shown after 15 ms (7 without the share),
  the share limited by the line to 15 MiB/s.
- **Console run of build `87938f18`, 2026-12-24:** the phone's picture and touch work. A game loaded from a network share, with the
  phone, held 59.94 pictures a second in three minutes in a row of play (99 % within 17.1 ms, the longest 35 ms). The phone got
  59.9 pictures a second of 80 to 93 KiB, 39 to 45 Mbit/s, compressed in 1.4 ms and shown after 13 ms (30 at worst). The GamePad's
  motion works too. No run without the phone was made in the same place, so the cost itself is not measured there yet.
- **Open:** a title without its update stops at its start on a null pointer, twice at the same instruction with the same registers,
  in the interpreter and in the recompiler alike. Cemu's wiki and issue 1823 report it playable without the update on a PC.
- **New libraries:** libjpeg-turbo 3.2.2 and Nayuki's QR Code generator `9a217d44`.
- **libsmb2** `cd6862afd091` → `994bc1537889`: an ECHO is sent and answered outside the session.

## 2026-12-23 — Which settings need a restart, measured (PC-tested; console run pending)

- **The test** (`ps5/tests/guest/run-settings-live.py`, in the host tests): a Wii U program of mine runs as an installed title
  and each of 40 settings is changed through the In-Game Menu's own code while it runs, or on the Settings pages between two
  games. The picture, the sound at the console's audio port, the thread turns and the draws left out are compared before, after,
  after the game's restart and after Cemu's. No setting of a game needs a restart of Cemu.
- **Latency** of a game's own was never used, not even after a restart of Cemu, and a change on the Settings page waited for
  Cemu's restart: Cemu reads it once, when it starts. It is read for every block of sound now.
- **Used at once now:** Thread quantum, Async shader compile, Latency, the TV's and the GamePad's Device.
- **Community patches that replace a shader** said they applied at once and did not: Cemu keeps the old shader's pipelines under
  the same hashes. They are forgotten with it now, for turning on, turning off and presets.
- **Community patches that change a resolution** said they applied at once when turned on, as Cemu knows a pack's texture rules only
  while it is active. They ask for the game's restart now and wait for it whole, instead of applying in part.
- **The patches' message** says to restart the game; it said Cemu.
- **Still read at the game's start:** Load shared libraries, Launch with gamepad view, Use Update, CPU Mode, Shader multiplication
  accuracy (changed live, old and new shaders multiply differently) and the TV's Channels (live, the sound plays at a wrong pitch).
- Not measured, as the PC has no console display or driver: Display Resolution, Refresh Rate, VRR, the Debug page and Search USB
  Drives, which say they need Cemu's restart.

## 2026-12-23 — The Wii U Menu look on every page and in the game (PC-tested; console run pending)

- **Pages.** Game Settings, Community Patches, Input settings, Account, Folders and the keyboard stand in one glass frame
  with the page's button and title over a line, rows as in Settings, and what Circle does in the dark corner.
- **Library and About** have no header in the two Wii U Menu themes; Circle goes back to Home's dock. The clock is on them.
- **Questions and downloads** are dialogs with the title strip and dark bars. The patches' download stands over Home.
- **In-Game Menu** (`ui/WiiUInGame.cpp`): the light over the paused game, tiles with buttons, glass panels, the pages in the
  launcher's frame. What it holds and its buttons did not change. The software keyboard and the messages follow.
- **Letters in the game** are the launcher's (M PLUS 1, or Nunito in the other themes) at the picture's own size, where Cemu's
  32 px font was stretched. `ImGui_GetInterfaceFont` in `imgui_extension` makes them, with Cemu's font when the file is missing.

## 2026-12-23 — The Wii U Menu look measured on the original (PC-tested; console run pending)

- **References.** A screenshot of the console's menu, the parts Theme Café's documentation names, and the System Settings
  picture in Nintendo's operations manual (page 19). WII-W, a recompilation of the menu, runs the console's own files and
  holds no layout to go by. Nothing of the console's is copied: shapes, icons and colours are drawn here.
- **Home.** Rows, dock and page marks at the measured places; tiles of clear glass; "Start" and corners around what is chosen;
  the name in a large translucent bubble (under the tile in the top row, where the original's place is not known to me);
  arrows hollow behind; each dock button a shape of its own. No clock on Home, as on the console.
- **Settings.** A category fills the screen: its tile, its settings, all categories in a row below, the dark corner with
  Quit. Left and Right turn categories, Down or Cross goes in. The description, on the console's TV, is under the settings.
- **Dialogs** have a title strip, glossy rows and the dark Close bar; a game starting shows its picture.
- **Letters.** M PLUS 1 (SIL OFL 1.1) in the two Wii U Menu themes, the nearest free font I found. The other themes keep Nunito.

## 2026-12-23 — A game's second run was slow and kept old settings; a stutter once a second; one look (PC-tested; console run pending)

- **Seen on the console.** A game held 60 pictures a second the first time and under 30 from the second start on, until the
  app was closed. A resolution chosen between two runs did nothing: the log had the new preset and the old `rendered at`.
- **Cause.** `GraphicPack2::Reset()` empties the list of active packs at a title's end and leaves each one marked as
  activated, so the next title's `Activate()` returns at once: no FPS patch, and the texture rules of the first run. On a PC
  a game usually ends with the process.
- **Fix.** At a title's end each active pack is deactivated for good: patches, code caves, callbacks, texture rules, output
  settings, refresh rate and replaced files (with their redirections) go, and are made anew at the next start. Its output
  shaders go with the renderer they were made on. Unloaded modules leave the packs' list of modules, which Cemu never told.
- **A pack's own output shader on Vulkan.** Cemu gives it the OpenGL vertex shader, which Vulkan does not compile; the
  GPU thread stopped with it. It gets the Vulkan one now.
- **The stutter.** With Cemu's overlay on, `LatteOverlay_updateStats` asked for the memory in use once a second on the GPU
  thread, and `ps5_heap_stats` counts every block of the heap with its arenas locked: 200 ms for 1.5 GiB on a PC, about 25 ms
  late a second in the log. The figure is mapped memory, which needs no count: `ps5_heap_mapped` (SDK patch `0002`).
- **The heap between games.** It is trimmed when a game ends, and what is still in use is logged, to tell a leak from
  fragmentation (1.3 to 1.8 GiB stayed mapped after a game).
- **Upscale filter** changes at once from the In-Game Menu, as Cemu reads it for every picture; Settings' own value is kept
  apart from a game's in `settings.xml`.
- **Theme.** The Wii U Menu look on every screen, not Home alone, and a dark one: Wii U Menu Dark.
- **Test.** `run-gfx-test.py`, `between_games`: three games in one process with a pack that has presets, a code patch, an
  output shader and a replaced file, and another preset after the first. With the packs left as Cemu leaves them, all
  three are rendered at the first size.

## 2026-12-23 — The second game of a session froze or crashed (PC-tested; console run pending)

- **Two console logs, the same end.** The first game ran well (373 s and 168 s), the second one stopped: once at its first
  `GX2DrawDone`, once after 509 pictures. The GPU thread was busy 100% on one command, submitted nothing and did not wait
  for the GPU: the driver, which says a GPU that stops within 10 s, said nothing.
- **Cause.** Cemu keeps the game's occlusion queries in global lists (`LatteQuery.cpp`) and never clears them: on a PC a game
  usually ends with the process. Here games run one after another in one process. A game left with a query open handed it to the
  next one, whose first query ended it through the deleted renderer. Then `GX2DrawDone` waited for it for ever, or the
  freed memory it used made Cemu crash. Which of the two depends on what that memory holds by then.
- **Fix.** As a game's GPU thread ends it drops the queries, the texture readbacks (the same kind of list) and the queued
  commands the game left, before its textures and renderer go, and says how many in the boot log. The wait in
  `GX2DrawDone` also ends when the player leaves the game. A texture with two queued readbacks left the second one
  pointing at freed memory when it was deleted; both go now.
- **Test.** The graphics test program has `query=1`: a query every frame and one left open at the end. Three runs in one process:
  the build before this one crashed in the second run (`LatteQueryObjectVk::end`), this one gives three times the
  reference picture.
- Not proven to be the cause of the console going down at a start: that start came after a session closed from the
  PS5's menu while a game was frozen like this.

## 2026-12-23 — FSR1, and a glow that fell apart above 720p (PC-tested; console run pending)

- **Settings › Graphics › Upscale filter**, also in Game Settings: Cemu's own setting with its label, tooltip, choices
  and default (Hermite), and **FSR1**, AMD's FidelityFX Super Resolution 1.0. It is used when a game draws fewer pixels
  than its picture has on the TV, and changes nothing otherwise. A patch that brings an upscaling shader still wins.
- FSR1 is both of AMD's passes, EASU and RCAS (0.2 stops), in one output shader, so no picture is kept between them.
  The picture test works AMD's definition out on its own and compares: at 1080p and 2160p within 1.5 of 255, but for a pixel right at a cutoff of the definition. Its cost
  on the console is not measured.
- **One title's glow was stripes and squares with its Resolution patch above 720p.** The patch enlarges the small
  pictures the glow is blurred in, but the blur's steps are a fixed part of the screen and then skip pixels. Those
  pictures now stay at the title's own size (`GraphicPack2::ps5LeaveOutBrokenRules`); the rest is still drawn at the
  patch's. The boot log says so ("the glow stays at the game's own size").
- **A console that went down as the TV switched to 120 Hz at the start** (once; every start in the logs I have took the
  switch in about 1.9 s). Not explained yet. The sandbox helper is done more than a second earlier, gives back the
  root's references as it should in each of those logs, and the write helper starts much later. The boot log, with
  Boot Log: Always, is now forced to the disk right before the switch and right after it, so the next one tells.
  It was the start right after a session that was cut off with a game that had stopped at its first picture. So each log
  now also says how the session before it ended: closed, crashed or cut off, with its last line.

## 2026-12-23 — The crash report says more of what the title was doing (PC-tested; console run pending)

A title stopped in its own code on a null pointer on its first start without its update. The report named
the place and nothing that led to it. After the backchain it now also writes:

- the title's instructions before and at IP, before each of the first three return addresses, and the whole
  recompiled function when the host was in one;
- 32 words of the stack, and 16 at each register that holds an address of data;
- the thread's last library calls with their arguments and results, the newest first, repeats counted. Each
  core keeps its last 128 in a ring (`PPCInterpreterHLE.cpp`), written by its own host thread with no lock;
- the last files the title opened or did not find, as the report on a title that waits already had.

I also checked what stays in memory from one title to the next, as a suspect for that stop: guest memory (zero
at its next commit), the recompiler's jump table and functions, the loader's allocators, the default heaps,
and the start-up state of the system libraries. Each is reset at the title's end or at the next start; I found
nothing left over that explains it. That title's earlier starts had its update, so this was the first of its
unpatched executable here.

The report on a title whose cores do next to nothing now asks for less than 5% on each core (6% before) and
says that a light scene looks the same: a game at full speed had been reported.

## 2026-12-23 — A Wii U Menu theme (PC-built; console run pending)

- **Interface › Theme: Wii U Menu, the default now**, also where the settings saved before still name the old
  default; Cemu (the look until now), Acrylic and Pill can be chosen. Home as tiles in glass frames, a name bubble, page marks and a dock of buttons
  (FRONTEND.md). The other themes and pages are as they were: their preview pictures differ only in the pulse of the
  selection.
- The controller icon is drawn anew in every theme, and the theme's corner shows the GamePad or the Pro Controller,
  whichever the chosen game is played with.
- **A game that sends no picture:** after 20 s without a new one, before the first one too, the boot log says what its
  threads, its cores and the GPU thread do ("game: no new picture"). Until now this was told only after a first
  picture and with its cores idle.
- **A boot log after the console went down:** with Debug › Boot Log: Always the log is written before the sandbox
  helper starts, and forced to the disk every five seconds, before the write helper starts and at the exit. Until now
  the last lines, or a new session's whole file, could be lost with the console's file cache.

## 2026-12-23 — Stored pipelines are the ones the game asks for; the GPU thread has its own core; a profiler (PC-built; console run pending)

A console run confirmed the entry below: seven times Return to Library, each in under 3.5 s, and the write helper ran.
It also showed games hitching on shaders whose pipelines they had stored, one game that crashed and one black screen.

- **Pipelines loaded at a game's start were not the ones it then asked for.** Two mistakes of Cemu's, still in its newest
  main. The geometry shader that draws rectangles was made from the inputs of whichever pixel shader was last looked at,
  and depth, stencil and clipping came from the GPU's current registers, not the stored pipeline's. So such a pipeline was
  compiled for nothing at the start and again in the game; rectangles are the draws the game has to wait for. Both now
  come from the pipeline's own registers. The picture test runs its scenes twice with a shader cache: 11 of 11 stored
  pipelines are what the scene asks for, 0 of 11 without the fix.
- The `[cache]` lines say how many pipelines a game asked for as stored, how many were not in the stored ones, and how
  many were made differently and by what; and which rule made the game wait for one.
- **The threads a game waits for have a core each** (`cpu/ThreadLayout`), as in Crux2 and OGBox: the three Wii U cores as
  before, the GPU thread on processors 6 and 7, everything else on 8 to 12. Pipeline compile threads run behind the others.
  While a game's stored shaders load, all 13 processors compile.
- **Debug › CPU Profiler** (`diag/Profiler`, Crux2's): every 30 seconds, what the GPU thread, the Wii U cores, the
  recompiler and the compile threads work at, by function, and the game's busiest functions by address. The package has
  `symbols.txt` for it. Tested on threads of known work, with the address and thread sanitizers too.
- `perf: what made the late pictures late:` counts the late pictures by cause.
- **A game's shader caches are downloaded before it starts** from the same collection as the menu's Shader Caches, with
  their progress; Circle skips it. A cache that is here already is not downloaded again: only the collection's version is
  looked up, once a session for each game. Without an answer in eight seconds the game starts.
- **A second game could crash as it set up its controllers.** The callbacks the game before had registered with `padscore`
  were still there and were called. They are forgotten with their game now.
- **Use Update** in a game's Game Settings: Disabled starts the game without its installed update. One game shows a black
  screen after its first logos with its last update, in Cemu on every platform (cemu-project/Cemu issue 1823); there the
  default is Disabled.
- A title that shows no picture for 15 s gets its threads, what each waits for, and its last files in the boot log.

## 2026-12-23 — The game no longer waits for the console's disk, and neither does its exit (PC-built; console run pending)

On the console a game still hitched while shaders compiled, and Return to Library froze. The boot log had 95 gaps of about
one second. The console holds a title back once it has written about 1.3 GiB: every write then takes near a second, however
small, and three things made many small writes.

- **The boot log** (Debug › Boot Log: Always) wrote each line on the thread that logged it, often the graphics thread. A
  thread of its own writes now, about once a second, as OGBox's does. `ps5/tests/bootlog_test.cpp` gives it a file that
  takes 0.9 s a write: no thread is held back and no line is lost.
- **The driver's shader cache** (`ps5/patches/PS5_Mesa/0029`) made two writes for each compiled shader, and its close
  waited for thousands of them: the freeze. They are gathered in memory and written in pieces of a megabyte or more.
  With 0.1 s a write on the PC, 100 shaders took 203 writes and a close of 20 s, now 3 writes and 0.3 s. A close takes
  about five seconds at the very most; what is not written by then compiles again another time.
- **Cemu's own shader, SPIR-V and pipeline caches** (`src/platform/ps5/storage/CacheFile`) made two writes for each new
  shader too, on the thread that compiles it. They are gathered in the same way. A process killed at any moment leaves
  only whole entries (`file cache` in the host tests).
- **The write helper** (`ps5/broker`, `write-helper.elf`), from OGBox: a process of its own that the console does not hold
  back. It writes the caches on the console's storage. It needs a payload loader, as Search USB Drives does; without one
  the title writes them itself. The boot log says which (`write helper:`).
- The exit's steps are in the boot log with their times (`GPU thread: exit:`).
- Mesa main 6ba18dfde6c2 merged (`0030`).
- The driver changed, so each game compiles its pipelines once more at its first start with this build.
- What remains: a pipeline whose draw cannot be skipped is still compiled while the game waits, about 50 ms each, the
  first time a game needs it.

## 2026-12-23 — A game's second start no longer waits for its own shader cache (PC-built; console run pending)

A second start on the console still loaded pipelines for minutes: 4383 pipelines read back from the driver's cache took
515 s of thread time, one of them 59 s, with next to nothing compiled. The cause was in the driver. It saved the time
of use of 256 entries in 256 small writes, with the cache locked, and read the entries under that lock too. A small
write takes 2 to 4 ms on the console, and all 12 loading threads waited for it.

- **Reading the cache waits for nothing now** (`ps5/patches/PS5_Mesa/0027`): only the lookup in memory is locked. The
  times of use are saved in one write, at the close and at most about once a day for each part, or when a full part is
  compacted. That also spares the internal storage.
- Measured on the PC with 3 ms added to each write: 6000 entries on 12 threads, 18.3 s before and 0.03 s now. No wrong
  data with writes, compactions and a killed process in between; Mesa's own cache tests pass in both modes.
- **The driver's cache may hold 4 GB** instead of Mesa's 1 GB, so a large game does not push another's shaders out. The
  boot log's `driver: shader cache` line says how much is in it.
- Mesa main 874418e5f766 merged (`0028`), libsmb2 cd6862afd091.
- The driver changed, so each game compiles its pipelines once more at its first start with this build.

## 2026-12-22 — Titles that need the Wii U's Mii files start without them (PC-built; console run pending)

One of my games crashed on the console at the same null address in two versions, and ran once Cemu's community patch for
it was on. The cause: the title uses the Mii library without checking that it started, and it cannot start without four
files of a Wii U system title.

- **System Files** takes the four Mii files (Settings, Folders).
- **Without them** the title's Mii check is skipped at its start, by module checksum, exactly as the community patch does.
  It no longer depends on the patches being downloaded. The boot log has a `Mii files:` line for these titles.
- With the four files and the community patch off, the game's own code runs.
- A Folders list longer than the page no longer draws its rows over the title.
- Cemu main c9f3f1b43562 merged (its emulated USB mouse and keyboard, off by default and without input on the console
  yet), libsmb2 cb572cb63dd9.

## 2026-12-22 — A game's stored shaders load on all of the console's free CPUs (PC-built; console run pending)

I saw on the console that shaders load extremely slowly at a game's start. The Wii U's cores start only after it, so
the title's 13 CPUs were nearly idle: 2 threads compiled shaders and 4 pipelines, each busy the whole time (the largest
cache on the PC: 149 s of shader work in 75 s, 1573 s of pipeline work in 399 s).

- **12 threads for each stage** at a game's start. While the game runs it stays at 2 and 3, as before.
- **32 heap arenas** instead of the payload SDK's 8 (`ps5/patches/PS5_PayloadSDK/0001`, from my RPCS3 port, where the
  console showed 9 of 13 compile threads waiting for the heap with 8, and 1 of 13 with 32).
- The queue of stored pipelines holds 1000, not 50 with a 10 ms sleep: pipelines read from the driver's cache emptied it
  long before the sleep ended.
- A load that is stopped now waits for its compile threads before the renderer goes.
- Measured on the PC (4 cores), a real cache of 1211 shaders and 1922 pipelines: shaders 3.2 s before, 1.7 s now, with 4
  threads for 2. The pipelines are unchanged there, because 4 threads are all the PC has. The console's times are not
  known yet: the `[cache] the title's start` line has them (TESTING §5.29).

## 2026-12-22 — Named controller profiles, a second controller, and the account (PC-built; console run pending)

- **Named controller profiles**: Cemu's profile box in Input settings: save as, load, save over, delete.
- **A second controller for a player**: Cemu's own rule, each button on one of the two. A capture listens to both.
- **The account can be changed**: Mii name, Mii (from a file), Birthday, Gender, Email, Country, and accounts chosen,
  made and deleted. FRONTEND.md ("Account") says how.
- Two things Cemu does not do, found on the way. Its rename leaves the old name inside the Mii's data, where games read
  it. And `nn_act`'s service fills its account data once per process, so in a second game of the same run a change would
  not have been seen; on the console it is now read at each game's start.
- `account.dat` is written beside itself and then renamed, with the file before it kept.
- Tests: the launcher's own `InputSetup.cpp` and `AccountServices.cpp` now run in `input profile` on Cemu's
  InputManager and Account; the pages in the preview.

## 2026-12-22 — M9 begins: the measurement (PC-built; console run pending)

- **`perf:` and `slow:` lines** in the boot log for every game (`diag/PerfStats.h`): pictures a second and the pace, the
  time between pictures, what the GPU thread waits for, how busy each Wii U core is, submits, sound underruns. TESTING §6
  says what each means, §5.30 how the baseline is taken. No default changes before it.
- TESTING §6 measured speed as emulated time against console time. Cemu's clock follows the console's, so that is always
  100%; it is now the pictures against the pace the game holds.
- The largest cache of the collection (9276 shaders, 54,145 pipelines) loads whole on the PC with lavapipe: 1.1 GB at its
  peak, 478 s. The console starts 4 threads for this where Cemu starts up to 8, before the Wii U's cores run: M9's first
  candidate.
- libsmb2 at its newest `master` (its two new commits change only the RPC server, which this build leaves out).
  `check-sources.sh` compares imgui with imgui's newest release; it had called ours, which is newer than Cemu's, behind.

## 2026-12-22 — Shader and pipeline caches for a game, downloaded from the launcher (PC-built; console run pending)

- **Shader Caches** in a game's menu: what is cached, a download from chriztr's collection, and Cemu's "Remove shader
  caches". A download is merged into what the console has, never put over it. FRONTEND.md ("Shader Caches") says how.
- The community patches' download now uses the same fetch code (`frontend/HttpFetch`); its behaviour is unchanged.
- Checked against the collection as it was today: all 73 archives merge, and Cemu's own `FileCache` opens each of the 146
  merged files and reads every entry. One of them loaded by Cemu on lavapipe: 1211 shaders and 1922 pipelines compiled,
  none without its shader.
- Not measured: the time and memory the first start takes on the console with a large cache (TESTING §5.29).
- Tests: `shader caches` in the host tests; the page in the preview.

## 2026-12-22 — Both of the Wii U's screens on the TV, and the touch cursor (PC-built; console run pending)

- **Screen Layout:** side by side, top and bottom, or picture in picture, with the second screen's position and size, in
  Settings, for one game, or from the In-Game Menu at once. One Screen, Cemu's way, stays the default. FRONTEND.md
  ("The In-Game Menu") says how they behave. This completes M8's deliverables.
- **The touch cursor** shows where a finger on the touch pad is, whenever the GamePad's screen is on the TV.
- With one screen the draw path is the old one: the existing reference pictures are the same to the pixel.
- Tests: `screen layout` in the host tests; ten layout pictures in `gfx` (1080, 1440 and 2160 lines, a GamePad picture
  every second frame, the screens swapped, paused, no GamePad picture, the cursor); the menu's page in the preview.

## 2026-12-22 — A game's own settings; the interpreter's multiply-add as on the PC (PC-built; console run pending)

- **Console run of 1c0c888b, the CPU test program, Multi-core recompiler:** 25 of 25 checks, the clock within 0.8 ppm,
  audio, threads and timers right; 83 of 87 results are the PC's. This is the first proof on the console that the JIT
  computes what PC Cemu computes. (`ps5/tests/guest/results/2026-12-22-ps5-multicore.txt`.)
- **The four that differ had one cause.** They are all `fmadd` and its relatives in the interpreter. The console build is
  compiled for Zen 2, which has fused multiply-add, and clang turns `a * b + c` into it; PC Cemu is built without FMA, and
  the recompiler emits a multiply and an add. So the same guest instruction gave another last bit before its code was
  compiled than after. The interpreter's three files built for the PC with the console's flags give all 87 of the console's results;
  with `-ffp-contract=off` they give all 87 of the PC's. The flag is in `ps5/cmake/ps5-toolchain.cmake` now, for all
  of Cemu. No game's fault is known to come from it.
- **The text over the game was tiny on a 4K TV.** Cemu draws its overlay, its notifications and the games' error dialog
  in fixed pixels times the desktop's display scale, and the port said 1.0 for any picture. The scale is the
  picture's height over 720 now, Cemu's window as it opens: three times the size at 2160 lines, with the boxes' margins. The
  In-Game Menu always followed the picture. Crux2 had the same fault and the same kind of fix.
- **Game Settings.** A game's own CPU, graphics, audio and controller settings, in the launcher and in the In-Game Menu,
  as OGBox and Crux2 have them (FRONTEND.md, "Game Settings"). It replaces the menu's Edit game profile.
- A volume changed in the In-Game Menu was lost at the next change in Settings (the launcher kept its own copy). Fixed.
- A game profile's controllers stayed for the games after it in the same session. Fixed.
- Tests: `game settings` in the host tests; the pages in the preview; the overlay at 720 and 2160 lines in `gfx`.

## 2026-12-22 — The data folder is chosen at the first start; the community patches come by themselves (PC-built; console run pending)

- **Data Folder.** The first start asks where Cemu keeps its data, and Settings › Folders › Data Folder moves it
  later, as OGBox does. The settings, the games folder and the shares stay in `/data/cemu`. FRONTEND.md
  ("Folders") says what moves and how a move that stops ends. The engine is a port of OGBox's
  (`storage/DataFolder`), with a free-space check, Cancel while it copies, and a refusal of a `/mnt` folder
  with no drive behind it. It writes through the title itself: OGBox's write helper is not here, so a large
  move onto the console's storage can slow down once the firmware limits writes.
- **Community patches.** (The name shown everywhere now for Cemu's graphic packs; keys, files and folders keep Cemu's.) Downloaded at the first start with a network, then only compared by the
  release's name at each start and updated when there is a newer one. Before, only on request.
- Tests: `data folder` in the host tests (both drives the same and different, a power cut, a full stop and
  going on, Cancel, a USB drive in another port), and the pages and the start in the preview.

## 2026-12-22 — The boot log says what the shader caches gave; Shader Dump writes a file once (PC-built; console run pending)

Console run of 1c0c888b: the black characters are gone, and a game that crashed runs with its community patch
pack. The question left: are shaders used again at the next start?

- The log could not say. By its times one game's first picture came 7 to 10 s after the start in four starts
  without diagnostics, and 15 to 22 s in four with Shader Dump and No Fast Clears on. Shader Dump wrote every
  stored shader again at every start (26 MB in that session). 1c0c888b's first start also made every SPIR-V
  shader again (its cache number is new).
- `[cache]` lines: at a title's start, every 60 s and at its end, the shaders from Cemu's cache and those
  compiled, and the pipelines that were ready, read from RADV's disk cache or compiled, each with its time. To
  tell the last two apart a pipeline is first asked for from the caches only.
- A dump that is there with the same content is not written again.
- On the PC: the second start of the graphics test takes all its shaders from the cache (a test now,
  `--keep-shaders`), and the console's RADV built for the PC finds its pipeline in its disk cache at the second start.
- Cemu main cf79c58637cd merged (a vcpkg change, not in this build), libsmb2 e6b47fe4bea5, libnfs b66a92531629.

## 2026-12-22 — The black characters: an input no vertex shader writes; Return to Library started the game again (characters confirmed on the console)

**The black characters.** A captured frame of a0f0acd3 from the console (433 draws) gave the answer. The draw
of a character's body wrote NaN into red, green and blue with the right alpha, and the replay of that draw on
the PC, from the same inputs, gave its skin colour.

- The pixel shader reads an input (semantic 64) that the game's vertex shader does not export. The Wii U's GPU
  gives such an input the default its `SPI_PS_INPUT_CNTL` register names. Cemu reads the register's default
  bits and did not use them, so the Vulkan input was one the previous stage does not write: undefined.
  lavapipe makes it 0. Mesa's `nir_opt_undef` makes an undefined value NaN where that removes arithmetic, so
  the colour was the constant 0x7fc00000. RADV built for the PC from the console's Mesa tree
  shows it: 10 such constants in the captured pair's output, none with the input written.
- 7 of the frame's draws, 6 shader pairs, read that input. Bloom and exposure then spread the NaN.
- The vertex shader now starts every input of the pixel shader with its default, and declares the ones it has
  no export for; the exports follow and replace it. The geometry shader Cemu draws rectangles with writes
  them too, and declares its built-in block as the vertex shader does (Vulkan's validation layer asked for
  that). The SPIR-V cache's number is one higher, so shaders of older builds are not used again.
- Not covered: a game's own geometry shader without an export the pixel shader reads, and a graphic pack's
  vertex shader, whose source is the pack's.
- `run-capture-test.py` has a new scene, `scene=defaults`: the four defaults, as triangles and as rectangles.
  On a0f0acd3 15 of its 19 checks fail.

**Return to Library started the game again.** The pad hub keeps a press until it is read, and nothing reads it
while a game shuts down. The launcher came back with the Cross that had chosen Return to Library still
waiting, and took it for Play (the boot log: 3 frames, "ended by Play"). The launcher now empties the hub
before its first frame, and a button still held counts only once it was let go (`NavInput::Begin`).

## 2026-12-21 — Interface › Theme: Cemu, Acrylic, Pill (PC-built; console run pending)

- A Theme setting (key `theme`, default Cemu) with two dark palettes from PS5_VKHomebrewUI 2188642a, the UI
  kit PS5_VulkanTemplate 91179df7 pins. Of its thirty themes, half differ from each other mostly by a button
  colour; these two suit the logo. The kit itself is not used: its screens and renderer would replace a
  launcher that works.
- Every colour written in the drawing code that a theme must change is now in `Palette`; the marks inside
  icons take the panel's colour. The Cemu theme's pictures are as before.
- `run-preview.sh WORK themes` draws every screen in both; the settings pictures change the theme with the pad.

## 2026-12-21 — Cemu's default graphic packs are on; the Wordmark setting is gone (PC-built; console run pending)

- A graphic pack whose `rules.txt` says `default = true` is on until it is turned off, as in Cemu (Q19); my hunk
  that kept them off is gone from `GraphicPack2.cpp`. The earlier test builds wrote every such pack to
  `settings.xml` as turned off at any change of a pack, so a file with their `header_logo` key is read without
  those entries; the next save writes the file without the key.
- Settings › Interface › Wordmark is removed: About and the splash show the wide logo whole.
- `run-gfx-test.py` covers the three cases (default, turned off, an old build's file) with the launcher's own
  settings code linked into `cemu-guest-host`.

## 2026-12-21 — The CPU test checks the recompiler's own results; two host tests that failed on a busy machine (PC-built; console run pending)

**The CPU test program had mostly checked the interpreter.** Cemu compiles on its own thread while the
interpreter runs the code, and the program's sections were over before their code was compiled, so all three
CPU modes gave the interpreter's 87 lines. On a busy machine a part of a section ran compiled and its sum
differed: `pause singlecore compare` failed that way (`ps-arith`, 1 of 14 paused runs under load, never in the
interpreter). The pause itself changes nothing.

- `compiled=1`: the program runs its sections unreported and calls a function it has not called before after
  each run; the recompiler's queue is worked in order, so once that one is compiled the rest is.
  `cemu-guest-host` watches the jump table and tells the program. The crash report's test waits the same way.
- `expected/pc-recompiler.txt`: 9 sums differ from the interpreter's. `ps_madd` differs in the last bit; the
  others only for NaN, values outside single range and overflow, and in condition bits the operation does not set.
  They are upstream's: `pc-core` and `pc-ps5abi` give the same lines.
- The pause test runs laps of the sections (`laps=4`), each against the first, and pauses in them: 492 laps
  under load, none different.
- The console's CPU Test Program passes `compiled=1` in the recompiler modes, so its next run says whether the
  console's compiled code gives the PC's results. That has not been run yet.

## 2026-12-21 — Capture Frame: one frame recorded draw by draw, and each draw replayed on the PC (PC-built; console run pending)

**One console run can now say on which side a wrong colour is made.** The black characters are still open:
no skipped draws, no RADV debug option and no accuracy setting changed them, and the code review found
nothing. What was missing is what a shader was given and what the GPU made of it. In-Game Menu › More ›
**Capture Frame** records the next whole frame after the menu closes (`src/platform/ps5/vulkan/DrawCapture.cpp`)
into `dump/captures/<n>/` in Cemu's user data: `index.jsonl`, one JSON object a line, and `blobs.bin`, the bytes
it points to (zlib level 1, the same bytes written once).

**What is in a capture.** For every draw: the shaders under the shader dump's names, the primitive and
counts, the render targets, the whole fixed-function state as Cemu's pipeline compiler works it out, the
textures (address, formats, size, range, swizzle, sampler, drawn by the GPU or loaded from memory), the
vertex buffers, and the uniform variables both as the CPU wrote them and as the GPU reads them. Nine probe
points (the screen's centre and the thirds around it, placed in each target by its own size) are read from
every colour, depth and stencil target before and after each draw. A draw that reached one also has its
indices, vertices, uniform blocks and every texture it samples, read back from the GPU. The shaders' GLSL
(made again from the program, as Cemu frees it), the SPIR-V from the shader cache and the frame's TV picture
are in it too, so a capture stands alone.

**Black drawn over black is seen.** Where a draw cannot depend on what is in its target (no blending, every
channel written, the target not sampled), the nine texels are given a mark before the draw and their own
value back after it if they still have the mark. A blended draw that changes neither colour nor depth is
not seen; that is the one gap.

**Cost and limits.** Without a capture a draw tests one pointer, and nothing is made or written. The one
captured frame ends the render pass and waits for the GPU at each draw. It writes at most 240 MiB (96 MiB of
it for draws without a depth test), at most 48 MiB for one texture (its largest mips are left out first),
and records no more inputs after 120 s; what is left out is said in the capture and in the boot log
(`[capture]` lines). Copies stay inside the mip they read, by the rule of the copy check. Waiting at each draw is a
stronger barrier than the game's frame has: if the characters are right in the capture's own picture, the
fault is one of synchronization.

**On the PC, `ps5/tools/read-capture.py`** prints the history of a probe point (each draw that reached it, the
texel before and after as floats and bits, NaN, infinity, black, zero or NaN uniforms, all-zero textures,
bytes the GPU read otherwise than the CPU wrote them), shows one draw whole, exports the textures as PNGs,
and with `--replay` draws the captured draws again on the PC's Vulkan driver (`ps5/tools/replay-draw`) from the
console's own inputs. The same texel means the console's GPU did what its inputs say, so an input is wrong;
another one means the driver side. When the capture has the console's SPIR-V that is replayed beside the
GLSL, which tells the console's GLSL compiler from RADV.

**Host test.** The graphics test program has a third scene, `scene=capture`: BC1 with seven mips, a cube map, a
half-float target (NaN in it) that is then sampled, uniforms the vertex shader indexes itself from
registers and from a uniform block, a draw sequence with a vertex buffer changed inside it, a depth test
that passes and one that fails, black on black. `run-capture-test.py` checks a capture of it against values
worked out in the test, replays every draw on lavapipe (each point must give the console side's texel),
changes a uniform and checks that the replay then differs, and checks that the captured frame of the 2d and
3d scenes is still the reference picture pixel for pixel. Khronos' validation layer, with synchronization
validation for the capture scene, has nothing to say. The console steps are TESTING §5.20.

I also built it once with limits of a few KiB: the capture still ends, the pictures it leaves out are named, and the
replay then gives no answer instead of a wrong one; with a copy buffer of 6 KiB (every picture copied in bands) all
checks pass.

## 2026-12-21 — Readback and query buffers: the memory types checked, each one in the boot log, readback data shown (PC-built; console run pending)

**The black characters are not a missing host-cached memory type.** The game reads 8x8 textures back to
the CPU (`[copy] readback: VkFormat 101 ... (Wii U format 0x11d)` and `VkFormat 107 ... 0x122` in the last
console log: R32G32_UINT and R32G32B32A32_UINT, Cemu's readback of an 8x8 `TM_1D_TILED_THIN1` copy,
`LatteSurfaceCopy.cpp`), so I checked whether that data can reach the CPU on the PS5. Upstream makes the
texture readback buffer and the occlusion query result buffer host-visible, coherent and cached, else
device-local, host-visible and cached, and maps them without checking. The console log lists eleven memory
types, and types 5 and 6 are `0xe` (host-visible, coherent, cached, on the 4096 MB host heap). That is
PS5_Mesa's integrated-GPU memory layout (`ps5-port` 6c28a5e, "an integrated GPU's memory, host-cached types
and host pointers"), which the pinned tree f34a8ab42839 has (its series base 75238ae4 descends from it):
`radv_ps5_describe_gpu` sets `has_dedicated_vram = false`, and `radv_physical_device_init_mem_types` then adds
the two GTT types with `HOST_CACHED`. So both buffers get type 5 at the first try, as on a PC. On the PS5 every
type is the same pool to the winsys (`radv_ps5_bo.c` ignores the domain), and every submission ends with a
`RELEASE_MEM` that writes L2 back (`radv_ps5_cs.c`, GCR 0x30c) before the fence Cemu waits on, so what the
GPU copied is in memory when the CPU reads it. The readback path is not the cause; the next console log
shows the data itself (below).

**Made robust anyway, and visible in the boot log.** The uniform ring, the texture readback buffer, the
occlusion query result buffer and the texture dump buffer are now made by `VKRMemoryManager::
PS5_CreateMappedBuffer`: upstream's property sets in upstream's order, then host-visible and coherent, then
host-visible alone. A buffer that cannot be made or mapped stops the renderer with an error instead of
mapping a destroyed buffer's memory (`CreateBuffer` no longer leaves a destroyed buffer's handle behind on
the PS5). A memory type without `HOST_COHERENT` is invalidated before the CPU reads a readback or a query
result. Each buffer's type is in the boot log: `[memory] texture readback buffer: type N flags F heap H
(bytes; asked for A)`, and the same for the uniform ring, the occlusion query result buffer and the dump
buffer.

**The first ten readbacks' data are in the boot log**: `[copy] readback N done: ADDRESS WxH Wii U format F
tile mode T slice S mip M, B bytes (Z not zero): first 16 bytes in hex`. All zeros there would mean the
GPU's copy delivers nothing. Data that is not zero would mean the black comes from what the game computes
with it, or from earlier in the frame.

**Host test.** The graphics test program has `readback=1`: at frame 2 it clears an 8x8 colour buffer to
(0.2, 0.6, 1.0, 0.0), copies it into an 8x8 `TM_1D_TILED_THIN1` surface, waits for `GX2DrawDone` and counts
the texels holding `33 99 ff 00`. The new `gfx readback` step of `run-host-tests.sh` runs it on pc-ps5abi with
`CEMU_TEST_HIDE_HOST_CACHED=1`, a test-host-only hook that hides `HOST_CACHED` from Cemu's memory type
search, as a driver without host-cached types would report them. The step checks 64 of 64 texels, the
buffers' types without `HOST_CACHED` in Cemu's log, the readback line's bytes, and the 2d picture against
the reference.

## 2026-12-21 — The In-Game Menu keeps its buttons from the game, draws a game draws once, the logo, a false copy warning (PC-built; console run pending)

**The In-Game Menu passed button presses to the game** (reported on the console, as it was in OGBox and
PSSwanStation). The pad hub already gave the game nothing while the menu was open, but the moment the menu
closed it gave the game the pad as it was: the Circle, Options or Cross that closed the menu was still down
and reached the game, and the motion samples queued while the menu was open were given to it at once. I
added a hold per pad, after OGBox's `ReleaseGate` and Crux2's quick menu (`input/PadMath.h`, `MenuGate`):
while the menu is open every emulated controller reads nothing pressed, its sticks and triggers at rest, no
touch and no motion (the samples are dropped, and Cemu's motion handler starts afresh after the close, so a
gyro cursor does not jump); once the menu closes, a pad stays that way until every button on it (and a
trigger half-way down) has been let go. The motors stop while the menu is open. The software keyboard keeps
its own block (the pad types on it, as before), the Hold Options short press still reaches the game as the
GamePad's +, and the hold of L1 and R1 that opens the menu is unchanged. The boot log says
`input: the In-Game Menu closed; the game gets the pad again once every button is let go (N pad(s) to let
go)` at the close and `input: player N: every button is let go; the game has the pad again` once per close.
The `input` host test opens the menu with L1 and R1 held, navigates, closes it with Circle held, holds a
second button, a trigger, and checks the game sees nothing until the last is let go (TESTING §5.17 on the
console).

**Draws a game draws once are no longer skipped while their pipeline compiles** (the black characters).
With Cemu's Async shader compile on (its default), a draw whose pipeline is still compiling is skipped.
Upstream's `IsAsyncPipelineAllowed` lets any draw with a depth buffer be skipped and keeps stream-out draws
for one game only. A draw the game makes once (a texture it renders into a small target and copies into a
compressed texture, a probe, a cube map) is then never made again, and what it made stays black for good:
an all-zero BC1 block decodes black. I ported the never-skip rules of Cemu-UWP by PrismFox67 (MPL-2.0, its
`D3D12PipelineCache.cpp` `IsLikelyOneOffTarget`) to Vulkan, for every game: no draw is skipped while the
game's occlusion query counts it, while stream-out is on, into a target of up to 256x256, or into a cube map,
a texture array or a 3D texture; upstream's other rules stay. The boot log describes the first 20 skipped
draws of a session (`[pipeline] draw N skipped while its pipeline compiles: target WxH, first color format,
stream-out, indices, occlusion query`) and counts them all when the title ends. Settings › Graphics now has
Cemu's own Async shader compile, in Cemu's words (label and tooltip of `GeneralSettings2.cpp:404-405`), on by
default as Cemu's, kept in Cemu's `<Graphic><AsyncCompile>`.

I also checked whether leaving out Cemu's driver pipeline cache file (`shaderCache/driver/vk`,
`CemuPS5_DriverPipelineCacheFile`) makes the PS5 skip draws a PC would not: Cemu first asks for a pipeline
with `VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT` (`PipelineCompiler::Compile(false, …)`) and
skips the draw if the driver would have to compile. It does not: RADV (`radv_graphics_pipeline_compile`)
returns `VK_PIPELINE_COMPILE_REQUIRED` only after `radv_graphics_pipeline_cache_search` misses, and that
search (`vk_pipeline_cache_lookup_object`) falls back to Mesa's disk cache when the object is not in Cemu's
`VkPipelineCache`, and every pipeline RADV compiles is put there (`vk_pipeline_cache_add_object`,
`disk_cache_put`). The PS5 build has the disk cache (`ENABLE_SHADER_CACHE`) and Cemu never asks for it to be
left out, so a pipeline of an earlier session is found as on a PC with the file kept; the file stays left
out. The first session of a game skips as many draws on both. Debug › Graphics Driver Test › No Shader
Optimizations turns RADV's cache off: with it, every session is a first session.

**The logo.** `ps5/tools/make-logo-art.py` makes one square picture for the home-screen icon and the
launcher's header: a dark tile with one blue outline and "Cemu" over "PS5" in white, the letters being the
wordmark's own shapes. It replaces two tries of mine that were rejected: a cut-out of a photo of the home
screen, which was soft, and an outline cycling through colours. The header shows it with "by Press5elect"
beside it and a soft blue glow that rises and falls every 4 s while the header is drawn. Settings ›
Interface › Animated Logo (on by default) turns the movement off. The wordmark stays on About and the
splash screen (Interface › Wordmark, the old Header Logo's key).

**A false "WOULD OVERRUN" in the copy diagnostic.** For a copy between a block-compressed and an uncompressed
image (BC1 128x128 mip 3 into an R32G32_UINT image, 16x16 texels) the diagnostic checked the extent against
both images in the source's texels, so a valid copy was reported as running past the destination. Vulkan
counts the extent in the source's texels, and one 4x4 block is one texel of the other: the destination's
region is now the extent divided by 4 (rounded up) when the source is compressed and times 4 when the
destination is, the offsets each image's own. The readback check counted a BC1 image's bytes as unknown; it
now counts 8 bytes a 4x4 block. Only the diagnostic changed.

## 2026-12-21 — Black characters in one game: what the code says, and graphics diagnostics for the next run (PC-built; console run pending)

In a console run after the profiles went into the package, a game whose profile sets
`streamoutBufferCacheSize = 48` still drew its characters as black silhouettes (their shapes and shadows
right), and some textures flickered. The rest of the scene drew right. Cemu 2.5 on an RX 5600 XT under
Linux (RADV) runs the same game with no visual problems, by Cemu's compatibility list. I had no boot log of
that run, so nothing below is confirmed on the console.

**What the code rules out or makes unlikely**

- *The profile.* Cemu does not read `streamoutBufferCacheSize` any more: `GameProfile::Load`
  (`src/Cafe/GameProfile/GameProfile.cpp`, the `Graphics` section) reads `graphics_api`, `accurateShaderMul`
  and `precompiledShaders` only, and the GPU buffer cache accuracy choice is commented out in
  `GameProfileWindow.cpp`. The streamout ring is a fixed 8 MiB (`LatteStreamout_GetRingBufferSize`). Putting
  the profiles in the package was right, but it changes nothing for this game: the entry "Console runs of
  285d44d0" was wrong to tie the black characters to it.
- *MXCSR.* The title runs in 0x1f80 (`sys/crt.cpp`, `ps5_fp_ieee`), threads inherit it through the platform
  layer's `pthread_create` wrap (the boot log's `mxcsr:` line checks it), and guest cores and fibers run
  with FTZ on and DAZ off as on the PC (`coreinit_Thread.cpp` PS5: hunk, `fiber/FiberContext.cpp`,
  `cpu/fp_env.cpp`). The compiler is told `-fdenormal-fp-math=ieee` (`ps5/cmake/ps5-toolchain.cmake`). The
  recompiler's host calls go through `cpu/AbiThunks.cpp`, which keeps XMM6–XMM15, RDI and RSI, and its
  floating-point helpers (`fres_espresso`, `frsqrte_espresso`) take and return one double in XMM0 under
  both conventions.
- *D24S8 and R4G4.* Desktop RADV lacks both too, and Cemu takes the same stand-ins there
  (`GetTextureFormatInfoVK`: D32S8, and R4G4B4A4 with a decoder), so an AMD PC that draws the game right
  runs those paths.
- *Streamout.* Cemu writes streamout through a storage buffer (`useTFViaSSBO`, `LatteDecompilerEmitGLSL.cpp`),
  as on the PC, and RADV turns NGG culling off for a shader that writes memory (`radv_consider_culling`).

**What is left, to be told apart on the console**

1. The PS5 GPU's mix of GFX10.3 programming with GC 10.1.3 blocks (PS5_Vulkan `HARDWARE_FINDINGS.md`): image
   compression (DCC, HTILE) and fast clears, cache flushes between a draw and the next one's reads, NGG
   culling, or one of ACO's optimizations. Moving characters are probably lit from what the game renders and
   streams out each frame, where the static scene can read baked textures; the flicker points the same way.
2. Cemu's accurate multiplication (`mul_nonIEEE`), which RADV turns into `v_mul_legacy_f32` and, with an
   add, `v_fma_legacy_f32`, an instruction GFX10.3 has and GFX10.1 encodes as `v_mad_legacy_f32`.
3. A format or streamout write the game uses that the PC does not see.

**Diagnostics** (Debug › Diagnostics; every default is the driver and Cemu as they are):

- *Graphics Driver Test*: None, No NGG Culling (`RADV_DEBUG=nonggc`), No Image Compression (`nodcc,nohiz`),
  No Fast Clears (`nofastclears`), Full Synchronization (`fullsync`) or No Shader Optimizations
  (`ACO_DEBUG=noopt`, with `RADV_DEBUG=nocache` so the shader cache does not hand back optimized shaders).
  Set before Vulkan starts (`vulkan/RadvEnv.cpp`); the boot log says what the driver got.
- *Shader Multiplication*: Game Profile, Accurate or IEEE, for every game (`LatteShader_GetDecompilerOptions`
  PS5: hunk); the log says which one shaders are translated with.
- *Shader Dump*: Cemu's Debug › Dump › Shaders, to `dump/shaders` in the data folder.
- Always on: a `[format]` line for each Wii U format a game uses, with the Vulkan format it got and whether
  it is a stand-in; a `[streamout]` line for each streamout shader (stage, buffers, strides, sizes, vertex
  counts, rasterizer), and one more when a write is cut short (at most 48 lines).

Built for the PS5 and tested on the PC only.

## 2026-12-21 — M8 built: the GamePad's screen, graphic packs, the In-Game Menu as Crux2's (PC-tested; console run pending)

I built this on the per-game profiles fix (c14c2890), after a console run of 285d44d0 in which a game ran at
about 59.5 pictures a second with the controller and the sound working, and the owner reported three
things: the GamePad's screen was black in game, the In-Game Menu had too little in it, and Cemu's graphic
packs (60 FPS, resolution) were missing. None of the following has run on a console.

- **The GamePad's screen.** I reproduced the black screen on the PC with the graphics test program's new
  GamePad scene. Cemu draws the TV's image only when the game sends a picture for the screen shown on it,
  and its swap presents a cleared image otherwise. With the GamePad's screen on the TV, 90 of 90 images were
  black when the game drew no GamePad picture (`drc=0`) and 45 of 90 when it drew one every second frame
  (`drc=2`). The screen shown now keeps its last picture (the Wii U's scan buffers do), and the TV's
  picture stays until a GamePad picture has come: 0 black images, and every shown picture equals its
  reference with 0 pixels differing, on both host builds (pc-core and pc-ps5abi). The boot log's `screen:`
  lines say which screen is shown and what each screen got.
- **Graphic packs.** Cemu's `GraphicPack2` loads the packs under `/data/cemu/graphicPacks` and each Graphic
  Pack Folder, through the port's file layer (so a share or a USB drive works). A pack is off until it is
  turned on (Q19). A game's Graphic Packs page is in its options and in the In-Game Menu. The download is
  Cemu's, with libcurl and Mozilla's certificate list in `resources/cacert.pem`, extracted into a folder
  that replaces the old packs only once whole. A pack's vsync of 90 Hz or more paces the game at 119.88
  pictures a second. The host test renders the test program with a 2x resolution pack: 2560x1440 and its
  own reference picture (21842 pixels differ from the 1x picture).
- **Community packs checked** (cemu_graphic_packs `496df203`): 410 packs, CC0 1.0. 101 say
  `default = true`, 14 set a `vsyncFrequency` and 114 redefine textures. The download of the latest
  release extracts 1491 files (13785084 bytes) on the PC. The packs are not shipped (Q20). One pack's
  output shader stops the GPU thread on Vulkan in upstream Cemu as well (RISKS R46).
- **The In-Game Menu** is Crux2's quick menu (Crux2 by Press5elect, after OGBox's): the paused game's
  header, five tiles (Resume, Screen, Screenshot, Graphic packs, Return to Library), NOW and More (Edit game
  profile, Overlay, Audio, Controls, Save Boot Log, Restart Game), with Triangle to choose and order More
  (kept in the launcher's config). The pages use Cemu's own labels and tooltips and apply changes as Cemu's
  windows do. Boot-log lines start with `menu:`.
- **Upstream checked**, nothing to take: Cemu `main` is still `2a7f632d`; PS5_PayloadSDK `88d6e41ec7ee`,
  PS5_VulkanTemplate `91179df760df`, PS5_Vulkan `7f492b4c6f67` and PS5_Mesa `25771336e69c` are the pins. Mesa
  `main` is at `8a95af82`, 18 commits past the merged `9232a22c`. None of them touches what the PS5's GPU
  uses (they are GFX13-gated or for other drivers, and ACO's GFX10 opcode table is unchanged), so I did not
  move Mesa.
- Tests: `run-host-tests.sh` passes (with the `gfx` GamePad and pack cases, `gfxpack`, the preview's In-Game
  Menu and Graphic Packs checks, and the settings inventory with the menu's entries).
## 2026-12-21 — The guest's side of the crash report; every emulated controller of Cemu's list (PC-tested; console run pending)

I worked from the owner's console run of 285d44d0. Nothing below has run on a console.

**The crash.** A commercial game stopped 11 s into play with SIGSEGV at `0x0000001000000018`: the guest
memory's base (`0x1000000000`) plus `0x18`. Symbolised with this tree's `llvm-pie.elf`, the host was in
Cemu's interpreter (`PPCInterpreter_LWZ`), called from `coreinit::__OSFiberThreadEntry` on a guest core. So
the game itself read a word at offset 0x18 of a null pointer. The report had only host registers, so
nothing said which code of the game did it, or why the pointer was null.

Does Cemu on the PC do the same? Yes, as far as its source says:

- `memory_init` (`src/Cafe/HW/MMU/MMU.cpp`) reserves the 4 GiB with `MemMapper::ReserveMemory`, which is
  `mmap(PROT_NONE)` on Linux (`src/util/MemMapper/MemMapperUnix.cpp`) and `VirtualAlloc(MEM_RESERVE)` on
  Windows (`MemMapperWin.cpp`). Only the `MMURange`s are made readable. The lowest is `CODE_LOW0` at
  `0x00010000` (`MMU.cpp`, `mmuRange_LOW0`), and `memory_enableHBLELFCodeArea` maps `0x00800000` for
  homebrew ELFs only. Nothing maps page 0.
- The interpreter reads guest memory with no check: `PPCItpCafeOSUsermode` (`PPCInterpreterImpl.cpp`,
  `allowDSI = false`) reads `memory_base + address` directly, and `PPCInterpreter_LWZ`
  (`PPCInterpreterLoadStore.hpp`) uses it.
- Upstream's handlers end Cemu on it: `handlerDumpingSignal` (`ExceptionHandler_posix.cpp`) writes the
  crash log and calls `_Exit(1)`, and `cemu_unhandledExceptionFilter` (`ExceptionHandler_win32.cpp`) writes
  the crash log on Windows.

The PS5 reserves the same way: `MemMapperPS5.cpp`'s `ReserveMemory` is `ps5::memory::Reserve`, a
reservation with nothing readable, and the same `MMURange`s are mapped (`memory_mapForCurrentTitle`). So
there is no PS5 mapping gap to fix. A game that reads a null field crashes Cemu on the PC too. If this game
does not crash on the PC, something the game got on the console was null where it is not on the PC (an HLE
answer, a file, a controller, a second game in one session: this was the session's third game). The new
report says which code read it, so the next console run can tell.

**The crash report.** On a thread that runs a PPC core, the report now also writes the guest's side, in
upstream's `ExceptionHandler_LogGeneralInfo` layout where upstream has one (`diag/GuestCrash.cpp`): the core
and its OSThread (name, stack), the guest address that faulted and its MMU range, whether the host was in
recompiled code (and which guest function: `PPCRecompiler_ps5FindFunctionByHostAddress`, a scan of the
recompiler's function storage), IP and LR with module and offset and their address in the executable, the 32
registers, the backchain from r1, and upstream's PPC thread list. Upstream writes these through fmt, its log
file and a mutex, which could hang in a signal handler. Here nothing allocates, every guest read is checked
against Cemu's mapped ranges first, and the thread list and the recompiler's lock are only tried. The host's
part is synced to the disk before the guest's part starts. Debug › Guest Crash Test makes the CPU test
program read a null field on the console, to check the report there (TESTING §5.15).

**Controllers.** The owner found too few controller types. Input settings offered four of Cemu's five
(no Wiimote), and a Classic Controller on a DualSense had no mapping at all: Cemu's `ClassicController` had
no default for the PS5 pad. Now:

- Emulated controller has Cemu's whole list in its order and words, and a third Wii U GamePad is not
  offered (Cemu's `InputSettings2::on_emulated_controller_dropdown`).
- A Wiimote has the Wiimote panel's Extensions, MotionPlus and Nunchuck, which set Cemu's device type, kept in
  `controllerN.xml` as Cemu keeps it. Cemu hides the panel's Classic box (its Wiimote has no Classic
  buttons to map), and so do I; the Wii U Classic Controller is the type for that.
- Default mappings on the DualSense for the Classic Controller (Cemu's SDL layout) and the Wiimote (my
  own; Cemu has none for a gamepad: FRONTEND.md, Input settings).
- The touch pad points the Wiimote, as the touch pad of Cemu's DSU controller does
  (`PS5PadController::GetPositionVisibility`). Cemu has no pointer from motion (gyro): its pointer comes
  only from a controller's position (a real Wii Remote's camera, a DSU touch pad).
- The boot log names every player's emulated controller at Play (Disabled ones too), and says once a
  channel that the game reads a Wii controller (`padscore.cpp`'s KPADRead hook) and its first press.

Tests: `crash report` (new), `input profile` and `ui preview` extended, `settings` blessed with Guest Crash
Test (TESTING §2.5). The pictures are in `ps5/docs/frontend/` (`controllers-classic.png`,
`controllers-wiimote.png`, `controllers-wiimote-nunchuck.png`, `settings-debug-guest-crash.png`).

## 2026-12-21 — Console runs of 285d44d0: Cemu's per-game profiles were not in the package (fixed; console run pending)

The package held none of Cemu's per-game profiles (`bin/gameProfiles/default`, 236 files, MPL-2.0, part of
Cemu). Cemu reads them from its data folder, the title folder here, and the boot log said so:
`cemu: gameprofile path: (not present)`. Every game ran on Cemu's general settings instead of what its
profile sets, such as a larger streamout buffer cache (`streamoutBufferCacheSize`), a CPU mode, or
`accurateShaderMul`. In a console run, a game whose profile asks for the larger streamout cache drew its
characters black.

- `ps5/tools/package.sh` puts every profile in `gameProfiles/default/`, and the release check requires
  exactly that set, each byte for byte Cemu's.
- Cemu looks a profile up by the title id in lower case. Fourteen of upstream's files are named in upper
  case and are never found on a file system that tells case apart (the console's, and Linux's: an upstream
  bug, worth reporting there), so each is stored under the name Cemu asks for.
- The boot log's `cemu: gameprofile path:` line now names the profile a game got.

## 2026-12-21 — M7 built: audio, the DualSense, a pausing menu, the software keyboard (PC-tested; console run pending)

I built M7 on the second hotfix (12c978f0). Everything below was tested on the PC only; none of it has run
on a console.

- **Mesa main 9232a22c366f merged.** PS5_Mesa `cemu-ps5-nightly` 7f4afa4dc0bc merges seven upstream commits
  after 00db82fb0ac5, with no conflicts. Two of them matter for the PS5's GPU: Daniel Schürmann's
  spirv_to_nir structured control-flow fixes, c53e5fee ("Preserve selection breaks across early merges")
  and 9232a22c ("Propagate continues through nested wrapper loops"). The other five are etnaviv, which is
  not built.
  - `ps5/patches/PS5_Mesa` 0026 gives tree `f34a8ab42839`, and `ps5/patches/PS5_Vulkan` 0013 gives tree
    `e86ae6cebfb4`.
  - deps.lock: `PS5_MESA=f4992c4d…`, `PS5_VULKAN=43beb84d…`.
  - The release archive's sha256 is `5bf4add11449…`. It still exports `wsi_videoout_set_flip_rate` and
    calls `ps5_title_videoout_vrr_unpeg`.
- **Audio.** `src/audio/PS5AudioAPI` (`IAudioAPI::PS5AudioOut`) is the console's one audio API, whatever a
  PC's `settings.xml` names.
  - The TV's sound and the GamePad's each open their own AudioOut port: one output thread a port,
    256-frame grains at 48 kHz.
  - The ring (`platform/ps5/audio/AudioStream`) starts at Cemu's latency. It trims back to the latency
    when the console's audio clock is slower than the guest's, so the sound stays where Cemu's Latency
    puts it.
  - Paused, it plays silence and keeps its place. Surround is mixed to stereo.
  - Underruns, drops and trims are counted for the boot log: a line a minute when there were underruns,
    and a summary at the close.
  - Settings › Audio has Cemu's Audio tab in its words: Latency, and Device, Channels and Volume for the
    TV and for the Gamepad. The values are Cemu's own `config.xml` values, so they are the same settings
    Cemu reads.
  - The devices are Default Device and DualSense Speaker. The speaker's port type (4) has not
    been seen on a console (RISKS R36).
- **The DualSense.** `src/input/api/PS5Pad` adds a controller API to Cemu's input system, one controller a
  player slot, read from the launcher's pad hub (`input/PadSource.h`).
  - The buttons, sticks and triggers come as Cemu's SDL controller gives them. The motion goes through
    Cemu's motion handler in SDL's units and frame (`input/PadMath`).
  - The touch pad is the GamePad's touch screen. A tap touches; a click is a button: + on the right half,
    − on the left.
  - The motors run at Cemu's Rumble setting. The light bar shows each player's colour.
  - When a game starts, a player with no profile gets Cemu's default: a Wii U GamePad on player 1's
    DualSense, a Pro Controller on each other connected DualSense, on Cemu's default mapping. The boot log
    names each at the launcher and at every Play (`input: player N: <controller> on DualSense N, connected
    (…, profile controllerN.xml` or `no profile saved; …)`). Once a game, it also says that the game reads
    the GamePad from Cemu's controller (or that no player is a GamePad), and once its first press. The
    owner's console run before M7 saw no reaction in a game; these lines tell where a pad stops. The
    controllers live in Cemu's InputManager for the whole run and the pad hub for the whole process, so the
    second game after Return to Library gets the same controllers.
  - Settings › Controls › Input settings is Cemu's Input settings for players 1–4, with Cemu's labels:
    Emulated controller, Controller, Rumble, Use motion, every mapping (captured as Cemu's panel captures
    them, Options or 5 s to cancel), and Default Mapping. Leaving a player saves Cemu's
    `controllerProfiles/controllerN.xml`.
  - Cemu's defaults are kept: Rumble 0% and motion off (OPEN-QUESTIONS Q14).
- **The pause.** The In-Game Menu now pauses the title.
  - `CafeSystem::PauseTitle` stops the cores at a gate in the scheduler, and `PPCTimer` stops guest time.
    The audio plays silence, and the GPU thread redraws the last picture at about 60 Hz.
  - `ResumeTitle` carries on from the same tick and the same sample.
  - The PS button's menu over the game opens the In-Game Menu too. The console's status is read every
    250 ms: byte 4, as Crux2 reads it (RISKS R40).
  - The menu has a second entry, Show the GamePad Screen, which is Cemu's toggle screen button.
  - With In-Game Menu Button at Hold Options, a short press of Options is the GamePad's + button.
  - Return to Library from a paused game ends it as before.
  - This closes RISKS R34.
- **The Wii U software keyboard.** While a game shows it, Cemu's ImGui keyboard is not drawn. My on-screen
  keyboard (`ui/OnScreenKeyboard`, also used by Settings › Folders) types into it with the pad, and the
  game sees no other input until it is gone.
- **120 Hz.** The guest pacing is unchanged.
- **A host test fix.** `cemu-guest-host --input-test` passed its 17 checks but aborted at the exit: Cemu's
  static InputManager was destroyed with its thread running. It now ends with `_exit`, as the other modes
  do.
- **Tests.** run-host-tests.sh has these new sections:
  - `audio`: 30 simulated minutes with no underrun and the latency held with the audio clock 100 ppm off
    either way; the pause; an underrun and the start again; the mix.
  - `input`: the pad maths; the touch within 2% (worst 0.03%).
  - `input profile`: `cemu-guest-host --input-test`, Cemu's InputManager with a stand-in pad and
    `controller0.xml` saved and read back.
  - `ui preview`: the new screens, as PNGs in `ps5/docs/frontend/`.
  - The `pause` (87/87 in each CPU mode) and `gfx` (0 differing pixels after a pause) sections came with
    the pause.
  - The settings inventory has 22 settings, with the six audio rows marked as Cemu's own `config.xml`
    values.
- **Credits.** The pad calls follow Crux2's and PSFlycast's. The pause's names and the keyboard hook's idea
  come from SSimco's Cemu fork. ps5/notices has each.
- **Console steps.** TESTING §5.9 (it now holds the input steps of the old §5.10).

## 2026-12-21 — Console run of 8f50990a: the launcher at 119.88 Hz; shares by address, and Quit (fixed; console run pending)

The second console run (8f50990a, system software 13.090.001) started, made the renderer in 2066 ms and
showed the launcher at 3840x2160, 119.88 Hz, for 67 s: 8003 frames, the median interval 8.34 ms, about one
late frame in 600. Two faults:

- **A network share given by its IP address could not be reached.** `shares: vfs: smb://192.168.2.1: port
  check: no address for 192.168.2.1 (lookup error 4)`, and Cemu's DSU client could not resolve `127.0.0.1`
  either. PS5_Vulkan's link recipe binds `getaddrinfo` to the platform layer's, which refuses every lookup.
  Crux2 binds its own; the shares port took Crux2's file systems but not that binding. Now
  `src/platform/ps5/sys/netdb.cpp` (Crux2's `ps5_libc.c` lookups) parses an IPv4 address and asks the
  console's resolver (libSceNet) for a name, and `link-title.sh` binds `getaddrinfo` and `freeaddrinfo` to it.
- **Quit ended in SIGSEGV** at address 0x6b0 in `~VkTextureChunkedHeap`, inside `~VulkanRenderer`: the texture
  heap asks `VulkanRenderer::GetInstance()` for the device while it is freed, and `g_renderer.reset()` had
  already emptied the pointer. The launcher, the game session and the program runner now delete the renderer
  as Cemu's GPU thread does (`frontend/RendererLifetime.h`): first the object, then the pointer.

## 2026-12-21 — Console run of 15b71184: a stack overflow at the start (fixed; console run pending)

The first console run of the test build 15b71184 (system software 13.090.001) stopped 0.57 s after the start:
SIGSEGV with the fault address one word under the stack pointer, the same frame 32 deep, at
`program + 0x1709b7d`. The build's own `link/llvm-pie.elf` names it `ps5_sysconf`, the last boot-log line
was `radv: pdev: creating the shader cache (disk_cache_create)`, and `rdi` held 47 (`_SC_PAGESIZE`).

- **Cause.** `ps5/tools/link-title.sh` bound `sysconf` to the platform layer's `ps5_sysconf` with
  `--defsym`. `ps5_sysconf` answers the CPU count itself and hands every other question to `sysconf`, the
  console's, but with the name bound that call reached `ps5_sysconf` again, forever. Mesa's disk cache asks
  for the page size when RADV makes its device, so every start ended there. `pthread_exit` was bound the
  same way to `ps5_pthread_exit`, which ends by calling `pthread_exit`: the first thread to call it would
  have done the same. The host tests do not link with this script, so they could not see it.
- **Fix.** Both are now wrapped (`--wrap`) instead, in `src/platform/ps5/sys/libc_wraps.c`: the CPUs a
  title's threads run on for `_SC_NPROCESSORS_ONLN` and `_CONF`, the console's `sysconf` for the rest, and
  the thread_local destructors before the console's `pthread_exit`. `link-title.sh` now refuses to bind any
  name to a platform stand-in whose member refers to that name; checked against the old list, it names
  exactly `sysconf` and `pthread_exit`.
- **Upstream.** The same binding is a trap for every title that binds these names. The platform layer's
  `ps5_sysconf` and `ps5_pthread_exit` could reach the console's functions by a name a binding cannot
  take; I note it for PS5_PayloadSDK.

## 2026-12-21 — Bug hunt round 5: M6's game runs (fixed; PC-tested; console run pending)

I read M6's game path again, looking for hangs, leaks between games and what the boot log misses, and fixed
what I found. Nothing was run on a console.

- **A GPU-thread error while a core waits on it.** A game that copies a surface on the CPU
  (`GX2CopySurface`) waits until the GPU thread has done the copy. When the GPU thread stopped on an error,
  that wait never ended, the title's shutdown waited for the core, and the console hung. The stopped GPU
  thread now drops what is still queued for it, so the core goes on and the title shuts down; the boot log
  is written out from the error itself, before the shutdown. A wait on a fence the GPU may still be working
  on is still never given up (RISKS R08).
- **A game ended while its GPU thread was still starting.** Cemu's thread that starts a title waited for the
  GPU forever and was never joined, so it could live on into the next game. It now leaves its wait when the
  title is stopped and is joined before the next title starts; an executable that cannot be loaded (or not
  enough memory for the Wii U's) returns to the launcher with a message instead of ending the process.
- **Renderers that never started.** A renderer deleted before or during its start crashed (its compile
  threads, the ImGui backend, the null texture) or deleted Cemu's output shaders twice; each part is now
  taken down only when it was made.
- **Descriptor pools.** The backbuffer's and the overlay's descriptor sets now use their own pools, so a
  full first pool no longer ends the game there (before, only the game's sets were covered). When a pool is
  added mid-game the boot log is written out, as such a pool faulted on the console once.
- **The boot log.** A write-out no longer turns every later line into a write to the NVMe: the log is
  written whole and stays in memory. Only the testing harness, Boot Log Always and a GPU stall of 10 s or
  more stream each line, and the stall's streaming stops when the GPU answers again.
- **Smaller things.** The launcher failing to come back after a game is shown and logged; a GPU error seen
  only after the game ended is reported; the In-Game Menu opens only once the game shows a picture and the
  press that closed it does not open it again; the graphics test's capture can no longer write into the
  next scene's run; program runs are taken down when their start fails.
- **Tests.** `cemu-guest-host --first-run` makes the first of the cycles go wrong on purpose: an error
  inside an asynchronous surface copy, a stop 0, 100 or 400 ms after the start (during the GPU's start), an
  error while the renderer starts, and a damaged executable; in every case the next game must draw the
  reference picture, and a hang fails the test. The graphics test program has `copy=1` for the copy. A new
  boot-log test checks memory, write-out and streaming. The reference pictures' lavapipe version is in
  `ps5/tests/guest/expected/lavapipe.txt`.
- **Docs.** `ps5/patches/README.md` names the Mesa tree of M6; TESTING §2.3's figures come from logs I kept
  (`ps5/tests/guest/results/`); FRONTEND says that Return to Library cannot end a hung GPU.

## 2026-12-21 — M6: first game boot (built; PC results recorded; console run pending)

I built M6 and tested what the PC can test; nothing was run on a console, so TESTING §5.8a stays unchecked.

- **The driver.** Mesa main `00db82fb0ac5` merged into the PS5 tree (`bd32bd43a668`), as the newest
  nightly before M6's work.
- **Play.** Play on the home screen and in the library starts the game. The launcher
  shows "Starting..." and shuts its renderer down; `frontend/GameSession` runs Cemu's own start
  (`PrepareForegroundTitle`, a new `VulkanRenderer` on the same display, `LaunchForegroundTitle`) and writes
  `game:` lines to the boot log: the title, Cemu's settings for the run, the renderer's time and swapchain,
  the first picture's time, pictures and memory every 60 s, and how the game ended. Cemu's defaults are kept
  (asynchronous shader compile on); only the test program compiles each shader before its draw, so its
  pictures never miss one.
- **The In-Game Menu.** The In-Game Menu button opens it over the game, in Cemu's ImGui overlay pass:
  Resume, or Return to Library, which shuts the title down. The launcher comes back in the same process on
  the tab Play was pressed on with the game focused, and the next game can be started. Until M7 the game
  gets no controller, and the menu does not pause it.
- **One process (RISKS R14).** I chose to keep every game in one process with a new renderer each time,
  because it is what Cemu itself does between games and it held on the PC: ten games in one process gave
  the same picture with about 7 MiB more resident memory a game. On the way I found that every game after
  the first drew nothing: `LatteRenderTarget_updateScissorBox` remembers the last scissor box in globals
  that outlive the renderer, so the new renderer was never given one. `LatteRenderTarget_unloadAll` now
  forgets it (a `PS5:` hunk; the same bug is in upstream Cemu and is worth reporting there). The relaunch
  fallback stays UNVERIFIED and is only taken if the console's cycle test fails.
- **120 Hz.** At 119.88 Hz each picture of the game is held for two refreshes from its first picture
  (`SetGuestPacing(59.94)`), and the launcher gets a new frame at each refresh after the game. At 60 Hz
  nothing changes.
- **GPU faults (RISKS R08).** A copy or a readback that would leave its image, a
  stored fetch shader Cemu cannot read and a full descriptor pool no longer reach the GPU or end the game (`PS5:`
  hunks). An error on Cemu's GPU thread no longer ends the process: the
  renderer goes into a faulted state, the game is shut down, the launcher comes back with "The game stopped"
  and the error, and the boot log is written out. A fence that does not finish is waited for in 1 s slices
  with lines at 2, 5, 10, 20 s and every 30 s, and the boot log is written out at 10 s; the wait goes on,
  as tearing down a running GPU is what hangs the console.
- **Test titles.** `ps5/tests/guest/gfx` is a Wii U program of my own (GPL-3.0-or-later, devkitPPC and wut,
  never packaged) with a 2D and a 3D scene drawn the same in every run. `run-gfx-test.py` runs it on Cemu's
  `VulkanRenderer` with Mesa's lavapipe on both PC presets: picture 60 of each scene is the reference
  (`ps5/tests/guest/expected/gfx-2d.png`, `gfx-3d.png`) pixel for pixel (0 of 921600 differ), `pc-core` and
  `pc-ps5abi` give the same, three games in one process give the same, and a GPU-thread error thrown at
  the first run's picture 30 stops that run, deletes its renderer and leaves the next ones drawing the
  reference. On the console, Debug › Graphics Test Program (or `testing.gfx_test=1`) runs it once on the
  display and saves its pictures for `run-gfx-test.py --compare`.
- **Checks.** `run-host-tests.sh` passes (the title test 6 of 6, the graphics test above); the CPU test is
  87 of 87 against the interpreter's results on both presets in all three modes; the launcher preview's
  checks pass, with new pictures in `ps5/docs/frontend` (Starting, the In-Game Menu, back in the library,
  the error message).
- **Console steps** are TESTING §5.8a: the graphics test against the PC's pictures with empty caches and
  again warm, from the Debug setting, at 120 Hz, ten games with Return to Library in one process, and, only
  with the owner present at 1080p, a game that stops on a GPU error.

## 2026-12-21 — bug hunt round 4: shares, USB drives, Settings > Folders and M5 (built; console run pending)

I went through the findings of the fourth bug hunt (shares, USB and folders; M5) and fixed them. All of it is
built for the PS5 and tested on the PC (host tests, the title test, the launcher preview); nothing was run on
a console, so TESTING §5.5a and §5.5b stay unchecked.

- **The title folder after the elevation.** Leaving the sandbox takes `/app0` away, and I only found the title
  folder before it: the boot log, `resources/`, `param.json` (120 Hz) and the share layer's shadow path all
  pointed at a folder that was gone. Now the title notes its `eboot.bin` (inode, size, mtime) first and,
  once elevated, looks for its folder under the names that reach it from outside (Crux2's list:
  `/mnt/sandbox/PPSA99250_000/app0`, `/data/homebrew/PPSA99250`, `/user/app/PPSA99250`, `/mnt/ext0|ext1` and
  `/mnt/usb0-7/homebrew/PPSA99250`), prefers the one holding that `eboot.bin`, and points the boot log and the
  shadow path at it. `ok_unbalanced` is logged as a warning. Crux2's elevation retry test is a host test now.
- **The MLC.** A share is refused as the Custom MLC path, a USB folder is tried with a test file first, and an
  MLC that cannot be used at a start (a drive not plugged in, a share in an older `settings.xml`) makes that
  start use the default MLC with a boot-log line; the setting is kept. Choosing an MLC reloads the accounts
  (under a lock the library's rebuild also takes) and the save list.
- **USB drives** are no longer scanned whole: only a folder named `cemu`, `cemu-ps5`, `wiiu`, `wii u` or
  `games` at a drive's top, as in Crux2. The internal and M.2 storage are not searched; a folder there is
  added in Game Paths (the browser names them Internal Storage and M.2 Storage).
- **The browser** reads a folder on a share as a job ("Reading the folder..."); the folder jobs keep their
  state in a `shared_ptr` (a cancelled job's thread used freed memory before). Console Storage is `/data`.
- **Shares.** The NFS form's rows were off by one (Save Changes did nothing); the default account (user and
  password rows) and an NFS share's uid/gid are saved; the keyboard has a symbols page (L1), a space key
  and a 255-character limit; `network.cfg` is written mode 0600 and a line it cannot read is logged by
  number only; a share that does not answer during a scan keeps its games in the list; the share list is
  read once whichever thread asks first.
- **Picking a server and a share (after the round).** The share form asked the network for servers but only
  printed up to three lines, and never asked a server for its shares. Now Find Servers (Triangle) is a pick
  list, "The file servers on this network", whose row fills the Server (and the Type when the server offers
  SMB or NFS only), and Triangle on Share / Folder lists the server's shares or exports, asked with the form's
  account, as Crux2 does it. Both run on the job thread with "working..." and Circle to cancel; the form takes
  no other button meanwhile, so the answer lands on the form that asked. The preview checks the picks, the
  refusals and cancelling.
- **System files** are put in place whole on a USB drive's exFAT too (the move-aside), never empty, not
  written again when unchanged; a `keys.txt` copied in takes effect at once (`KeyCache_PS5Reload`, keys only
  added); Restore is offered only for a file the screen copied in and asks first. Cemu's example key is
  not counted as a key.
- **M5.** Cemu's online features are really off: `GetNetworkService` answers Offline and the icon downloads
  are not asked for (a game's own network traffic is separate, and the docs say so). An `account.dat` that
  cannot be read is never written over. `make-test-titles.py` refuses a folder it did not make. Contents and
  the title test say that Cemu mounts the first DLC only; a failed preparation logs each part's reason; a
  save whose game is not listed shows its own icon; Settings › Account shows no Change on its information
  rows; the label is Cemu's exact "Custom MLC path"; the "Up One Folder" hint says Cross; a pulled USB drive
  no longer throws out of the save list, the account list or the shared-data check.
- **Notices.** NOTICE has the Crux2 and OGBox attribution terms and the BlackBearReloaded and Porpoise
  credits; the OFL text's header names no single font.

Host results (2026-12-21, Linux x86-64): every section passes; `folders: 50 checks, 0 failed`; `elevation
retry: all checks passed`; the title test `6 of 6 titles mounted, 6 of 6 test titles passed`, the third
run's files (with `PlayStats.dat` and `PlayDiary.dat`) unchanged, the damaged `account.dat` unchanged; the
preview's Folders checks all pass.

## 2026-12-21 — network shares, USB drives and Settings > Folders (built; console run pending)

I made Cemu run Wii U games from network shares and USB drives, and let the player choose game folders, the
MLC folder and the system files from any folder, the way Crux2's Settings › Folders does it. Everything
below is built and host-tested on the PC (`pc-core` / `cemu-guest-host`, Linux x86-64); nothing was run on a
console, so the console steps in TESTING §(shares, USB and folders) are unchecked.

- **A virtual file layer (`src/platform/ps5/vfs`).** A share path (`/smb/<name>/...`) is not one the system
  knows: `std::filesystem` and `std::fstream` fail on it. I ported Crux2's VFS and `ps5_shares` (which come
  from OGBox's `ogbox_shares` and Porpoise) onto a small `ps5::vfs` layer (`CemuVfs.h`) that Cemu's few
  game-data paths ask first when `ps5::vfs::IsVirtual` says so: `FileStream`, the title list's scan,
  `TitleInfo`'s format check, the host file device, and `ZArchive` (a `.wua` on a share is read through a
  positioned-read callback, `ps5/patches/ZArchive`). Every other path goes on unchanged, and the stock PC
  build is untouched (the hunks are under `__PROSPERO__`/`CEMU_GUEST_TEST_HOST`). SMB and NFS are built from
  libsmb2 and libnfs (newest `master`, pinned in `deps.lock`); their sockets get large TCP buffers inside the
  layer (OGBox), without which a share reads at about 18 MB/s. Shares live in `network.cfg` and are mounted
  at the start, before the scan, so a game folder that points into a share is found.
- **Leaving the sandbox for USB drives (`src/platform/ps5/elevation`, `sys/Sandbox.cpp`).** USB drives are
  outside the title's sandbox. I ported Crux2's elevation helper (with OGBox's step callback and refcount
  fix): at the start, if Search USB Drives is on, the title asks `elfldr` to raise its capability, then finds
  `/mnt/usb0..7` and `/mnt/ext0/1` and scans each for games. The SDK's own elevation (`ps5platform`) reaches
  only `/data` (an OPEN-QUESTION), so it is not used for `/mnt`. There are safety files
  (`/data/cemu/usb-off.txt`, `elevation-off.txt`) and a front-end switch; nothing exits the process.
- **Settings › Folders (`ui/Folders.*`, `frontend/FolderServices.*`).** The launcher has no Cemu headers, so
  it reaches Cemu's game paths and MLC folder, the shares and the file system through `IFolderServices`; the
  console implements it and the PC preview with a fake. The pages — Game Paths, Custom MLC Path, Network
  Shares, System Files — each choose from any folder with a folder/file browser (console storage, USB drives,
  shares), an on-screen keyboard and a number pad. A share is tested before it is saved, and the file
  servers on the local network can be found. The slow network work runs on a thread and is polled each
  frame, so the launcher never blocks. The system files (`keys.txt`, the four shared fonts, `otp.bin`,
  `seeprom.bin`) are copied once into the data folder, atomically and never empty, so the internal NVMe is
  written only when a file is actually picked; `KeyCache` leaves a `keys.txt` on a share untouched. The one
  new inventory setting is **Search USB Drives** (`<Launcher><usb_drives>`, default Enabled).
- **What is PC-proven.** `pc-core` builds; `cemu-guest-host` links with the SMB and NFS backends; the host
  tests pass (the VFS memory backend and positioned reads, the path-escape guard, the ZArchive callback
  reading the same bytes as a file, the title scan over a virtual tree, the `network.cfg` round trip, the
  share classifier, `KeyCache` leaving a virtual source alone); the launcher's PC preview draws every Folders
  page, the browser, the keyboard and the system-files page (`ps5/docs/frontend/folders-*.png`,
  `settings-folders.png`). The elevation protocol framing is checked by `build-elevator.sh`.

## 2026-12-21 — M5: basic Wii U system emulation (built; console run pending)

I built M5 on the PC and for the PS5. Nothing was run on a console: every result below is the PC's
(`pc-core`, Linux x86-64, Cemu `2a7f632d`).

- **The system at start.** The headless init already started Cemu's IOSU (kernel, ACP, FPD, PDM, CCR NFC,
  BOSS, crypto, FSA, ACT, MCP, NIM, ODM), made `mlc01` once and let `Account::RefreshAccounts` make the
  default account (80000001, "default") when none is there. The boot log now has a `system:` block after
  the core starts: the IOSU modules, `mlc01 found|created`, the accounts and the active one (with "created
  at this start" the first time), where each shared font comes from, keys.txt and its key count, and
  `online: off`.
- **Fonts.** CafeSystem's `LoadSharedData` reads `mlc01/sys/title/0005001b/10042400/content/Cafe*.ttf`, and
  otherwise `resources/sharedFonts/Cafe{Cn,Kr,Std,Tw}.ttf` in the title folder. Cemu's own files there are
  Noto Sans SC, KR, JP and TC Medium (OFL-1.1, about 26 MB), not Nintendo's fonts. `package.sh` now copies
  them unchanged, and `components.json` names them (`cemu-shared-fonts`).
- **Title formats, updates, DLC, saves.** Cemu's own code mounts every format; I added what the console
  needed and a way to see it:
  - `Code`, `Content` and `Meta` with capitals are found (`PS5TitleFolders`). `FileStream` already finds files whatever their case on the console;
    `fs::exists` does not.
  - A folder or file the scan found and left out says why, in Cemu's log: there is no key for the disc, a file
    every title has is missing, or Cemu could not open it. The launcher's library also gets the list (`CafeTitleList::PS5NotListed`).
  - A mount observer in `fsc` (a `PS5:` hunk): every mount and unmount, with the title data it comes from,
    for the boot log's `mount:` lines.
  - Saves: `iosu_acp`'s `CreateSaveMetaFiles` copied the game's `meta.xml` and `iconTex.tga` into the save
    at every start; now only when they differ.
- **Debug › Title Mount Test** (`frontend/TitleTest.cpp`; once, like CPU Test Program; `testing.title_test=1`
  for one harness run). For each game in the list, `PrepareForegroundTitle` mounts it as a launch does, and
  the boot log gets each `mount:` line, the parts (base, update, DLC, with their format and path), and the
  executable read back through the mounts (size, FNV-1a, its RPX header). The test titles (below) then run
  headless to their exit through `GuestRun`. That shows `LaunchForegroundTitle` ran. Any other game is only
  mounted and taken down again (`CemuPS5_UnprepareForegroundTitle`); the headless renderer is not safe for
  a real game. Then the titles left out, and `title test: … PASSED|FAILED`.
- **Test titles** (`ps5/tests/titles/make-test-titles.py`, never committed or packaged). They are the
  guest test program with made-up IDs (`00050000FFCE5x00`) and made-up keys, in every format: extracted
  (also with capitals), WUA (Cemu's zarchive) with update and DLC, NUS with update and DLC, a WUD whose
  update is installed in the MLC, a WUX, and a WUD whose key is not in keys.txt. I made the NUS, WUD and WUX
  images from the formats as Cemu reads them (`FST.cpp`, `wud.cpp`, `ncrypto.cpp`). They use raw,
  unhashed clusters; real discs use hashed ones, so that path is for the owner's own files on the
  console. The ticket's title key is encrypted with the common key read from Cemu's `ncrypto.cpp` when the
  script runs; it is not copied into the repository (Q3). The guest program got a `system` section
  (`system=1`, `update=1`, `aoc=<id>` from cos.xml): it reads each part's file through `/vol/content` and
  `/vol/aoc…`, and writes and reads back a file in its save (`SAVEInit`, account slot 1).
- **PC results** (`cemu-guest-host --title-test`, `run-title-test.py`): 6 of 6 titles mounted and passed,
  1 left out for want of its key, 126 `mount:` lines. Each title ran in 2.1 to 5.3 s:
  30 or 31 checks, 0 failed, the CPU sections' checksum `830e6fe893cae4df` as before. The update's
  `version.txt` won over the base's in the folder, WUA, NUS and WUD+MLC cases, and the DLC was read
  through `/vol/aoc…`. A second run in the same folder: each save's count went to 2, and the 16 files Cemu
  keeps were not written again (same inode and mtime): `title_list_cache.xml`, `account.dat`,
  `persisid.dat`, the saves' `meta.xml` and `iconTex.tga`, and `PlayDiary.dat`. `PlayStats.dat` is made
  once, at the second start (PDM, as on the PC). The CPU test program without `system=1` is unchanged:
  87 of 87 in interpreter and multi-core.
- **keys.txt is never emptied.** Cemu made a new keys.txt whenever it could not open
  the file, so an unreadable one was replaced by the empty template. Now a keys.txt that is there but
  cannot be read is left as it is, with a line in the log. Test: mode 0200, the driver run as `nobody`.
  The file was unchanged, the log said so, and the three discs were left out for want of their key.
- **Write-if-changed.** The title-list cache's (round 1) is now also built into the PC's guest host, so
  the test covers it. `persisid.dat` is written only when its text changes; Cemu rewrote it at every config
  load (twice a start).
- **Network.** A game's socket gets `SO_NOSIGPIPE`, so a write to a closed connection
  fails with EPIPE instead of killing the title. Online stays off: on the console
  `ActiveSettings::IsOnlineEnabled` is false whatever the account (Q11).
- **Launcher.**
  - Library has Games and Saves, switched with Left and Right. Saves lists each save in mlc01: icon, name,
    title ID (or "not in the game list"), accounts by Mii name, size, last changed.
  - Settings has an Account category with Cemu's labels and help: Active account, PersistentId, Mii name,
    and Network Service: Offline. It also shows the accounts and saves counted.
  - Game Information shows Save data, and a Contents list: each part's version, format, path, and where
    it is mounted.
  - Debug › Title Mount Test.
- **Cemu's files.** These changes are `PS5:` hunks (`__PROSPERO__`, or `CEMU_GUEST_TEST_HOST` where the PC's host
  tests need them). The stock PC build is unchanged.
- **Paths not on the console's disk** (for the network and USB game folders planned next). The scan
  (`CafeTitleList::ScanGamePath`), `TitleInfo::DetectFormat` and `PS5TitleFolders` use `std::filesystem`. A
  folder title mounts through `FSCDeviceHostFS`, and WUD/WUX, NUS and WUA read through `FileStream`. A
  network folder needs a hook in those three places. `TitleTest` and `CemuLibrary` go through
  `CafeTitleList` and `fsc` only, and make no assumption about `/data`.

## 2026-12-21 — bug hunt round 3 (M1 to M4)

A third review of M1 to M4 found these; I checked each against the code and fixed them. Built and
host-tested only; nothing was run on a console.

- **The CPU test program wrote to the console's storage.** Its run went through PDM's play time
  (`PlayStats.dat`, `PlayDiary.dat`, opened and written at `TitleStart` and `TitleStop`) and opened a shader
  cache for title 0. CafeSystem now knows a run is a test program's (`CemuPS5_SetTestProgramRun`, a
  `PS5:` hunk also built for the guest host): PDM's start and stop are left out and `LatteShaderCache_Load`
  opens nothing (`Shader cache: not opened for a test program`). Proof on `pc-ps5abi` (strace, and a
  second run in the same folder listed before and after): after the program is loaded the only writes are
  the driver's results file and, at a first run only, the empty `sdcard/` folder Cemu makes when wut's
  start-up mounts the SD card. PDM's own `SystemLaunch` at start-up still makes its two files once, as
  Cemu does on the PC.
- **Debug › CPU Test Program locked the settings.** It ran at every start before the launcher, so a
  program that hung (or a console that closed it) never let anyone reach the setting again. It runs once
  now: the start turns the setting off and saves that before the run, and does not run it when the save
  fails (it would run at every start). Holding L1 and R1 at start skips it; the pads are read once, before
  the run, and the launcher gets that reading (`StartPads`), so the reset and the skip agree.
- **Two title shutdowns at once.** The guest's exit (`OSShutdownThread` from `__PPCExit`, through
  `NotifyPPCProcessExit`) and the run's own `ShutdownTitle` could tear the title down together.
  `ShutdownTitle` and `NotifyPPCProcessExit` take one lock now, the second shutdown finds nothing to do,
  and a null implementation is checked.
- **The run left its exit watcher installed.** `GuestRun` set CafeSystem's implementation and never put
  the previous one back, and read a stale exit status when the guest had not exited. It exchanges it under
  the lock and restores it on every way out, and the status is read only after an exit.
- **CPU test clock marks were late.** The boot log's timestamp was taken after the line was written to
  storage, so the clock drift included the write. It is taken when the line arrives.
- **settings.xml could be replaced by a cut file.** `XMLConfig::Save` ignored `fflush` and `fclose` and
  renamed whatever it wrote over the file: a full disk left a short file, read at the next start as no
  settings and then saved over with defaults. On the console (`storage/SaveFile.cpp`, a `PS5:` hunk in
  `config/XMLConfig.h`) the stream's error, `fflush`, `fsync` and `fclose` are checked first; a failed save
  removes its temporary file and returns false. The file replaced stays as `settings.xml.bak` (a rename,
  no extra write), `Load` reads it when `settings.xml` cannot be read, and a start that finds only the
  `.bak` is not a first start. `save_file_test` writes to `/dev/full`.
- **Settings lost when the console closed the title.** Settings were saved only on leaving Settings, and
  closing from the PS button never gets there. They are saved on leaving a category now (the preview
  checks writes 0, 1, 1, 2, 2: in the category, after leaving it, after leaving Settings, after the
  set-back, at the end). The status line says "Saved when you leave the category."
- **Licence notices.** `stage-notices.py` read three licence texts from `../PS5_Mesa`, `../PS5_Vulkan` and
  `../PS5_PayloadSDK`, so a fresh clone with the trees where `build-radv.sh` also looks
  (`.deps/work/stack`, or `PS5_MESA_DIR` and the others) stopped at the notices. A text can name a checkout
  and the deps.lock pins now, read with `git show` at the first pin that has it. Proof: this repository
  cloned into a scratch folder with the three trees cloned into its `.deps/work/stack` and nothing beside
  it: the old script stopped at "licence text not found: ../PS5_Mesa/docs/license.rst", the new one stages
  28 parts, 29 files, the same bytes as here apart from the revision lines. robin_hood.h, fast_float.h
  (Apache-2.0 or MIT; I took MIT) and date.h, all in `eboot.bin`, had no notice; they have one now.
- **120 Hz pacing for games.** ARCHITECTURE and FRONTEND said the guest's 59.94 Hz frames are held for two
  refreshes (`SetGuestPacing`); nothing calls it yet. The docs and `Refresh.h` say it is planned for M6.
- **The launcher's frame loop.** The pacing interval was taken from the loop's start, before
  `BeginFrame` waited, so a slow acquire counted in the wrong frame: it is the time between frames shown
  now, and both clocks restart after a mode change. The self-test's frame rate is measured from frame 60
  to frame 601, past the first frames' shader and texture work.
- **Write count.** `fclose` closes its descriptor inside libc and cannot be wrapped in the title (RADV's
  link recipe wraps it for the platform's memory streams), so a reused number kept its old file. A number
  `fopen` gave is marked as the FILE's: a bare write through it (`write`, `pwrite`, `writev`) or an
  `fdopen` finds the file again; `accept` and read-only opens forget it; `dup`, `dup2` and `fcntl`
  `F_DUPFD` copy it. `write_wraps_test` links `WriteWraps.cpp` with the title's wrap list (33 checks; 10
  fail on the old code). This was round 2's open item.
- **GuestMapper.** A range placed anywhere above its hint marked all the space between as held, so a
  layer placing it 4 GiB higher took that space out of every later hint. Only a move up by less than the
  range's size (the kernel's rule) marks it now; otherwise the skip doubles. The mapper test has the case
  (it fails on the old code); with the moved-up model the large held range now takes 1 to 4 moves
  where the test wanted exactly 1.
- **Not mine, found on the way:** under strace (a slower run) the guest host's recompiler modes gave 1 or
  2 different sums (`ps-arith`, `int-shift`) against the interpreter's, on this round's code and on
  `c393d7cd` before it; without strace all 87 lines are the same in all modes. It looks like a function
  switching from the interpreter to the recompiler in the middle of a check. For M4's acceptance on the
  console: compare more than one run.
- **Checks.** `ps5/tests/run-host-tests.sh` passes (mapper 277 checks, write policy 34, save file 15, write
  wraps 33, settings inventory, init drift); `pc-ps5abi`: 87 of 87 against `expected/pc-interpreter.txt`
  in all three modes, twice each, the second run changing no file but Cemu's `log.txt` and the driver's
  own game profile and settings (start-up); the PC preview (shots and bench: 0 allocations a frame, one
  atlas texture, writes 0, 1, 1, 2, 2); the settings screenshots retaken (the status line, the CPU Test
  Program description); `PS5_RELEASE=1 ps5/tools/build.sh` passes from the committed tree (eboot.bin
  40,002,693 bytes, the release check passes).
- **Commits:** `dce780dc` (test run writes, shutdown lock), `e882f7e0` (one-shot, L1 and R1), `13da5d84`
  (frame loop), `d809fd04` (settings saved per category), `945f367f` (write count), `669a9cac` (save
  file), `01bcf7b8` (mapper), `ff26564b` and `88e4692f` (notices), and this documentation commit.
- **For the console** (TESTING §5.5 and §5.1b): the one-shot (the setting is off after one start, the
  boot log says so) and the L1 and R1 skip; settings kept after closing from the PS button in a category,
  and `settings.xml.bak` there after the second save; the self-test's rate.

## 2026-12-21 — M4a and M4b: guest code on the interpreter and the x64 recompiler (built; PC results)

I built M4 in both halves. Everything below is built and host-tested; nothing was run on a console, so every
console claim is built only.

- **The test program.** `ps5/tests/guest/` is a Wii U program of my own in C on wut: integer, floating-point
  and paired-single sections folded into checksums, denormal, rounding, NaN and signed-zero probes, thread
  ping-pong, a contended mutex, a condition variable, a sleep, an alarm and a clock mark every second. I
  built devkitPPC r51 (gcc 16.2.0, binutils 2.47, newlib 4.6.0) from devkitPro's buildscripts and wut
  v1.9.2 with wut-tools v1.3.5 from source into `/opt/devkitpro`. devkitPro's package server would not
  serve this machine. One trap: devkitPPC must be built with `CPPFLAGS=-DSTDINT_LONG32=0` exported for the
  whole build, not only for configure. Otherwise `uint32_t` is `unsigned long` and wut does not build.
  `deps.lock` pins the versions and the flag; `build.sh` refuses a compiler that has it wrong. The program
  is never packaged: the release check allows only the package's own files.
- **PC Cemu's answers.** I wrote a headless driver, `ps5/tests/guest/host`, which runs Cemu's core without
  wxWidgets through Cemu's own standalone-RPX path, and added the `pc-core` and `pc-ps5abi` presets. At the
  pin, the interpreter, the single-core recompiler and the multi-core recompiler all give the same 87
  lines, 25 checks pass, and the checksum is `830e6fe893cae4df`. `pc-ps5abi` puts the PS5's thunks and
  entry prologue into Cemu's real recompiler. It gives the same 87 lines in all three modes and makes 3
  thunks. The interpreter's lines are `ps5/tests/guest/expected/pc-interpreter.txt`, and `compare.py`
  compares a boot log against them.
- **An upstream hang.** The driver hung at the program's exit. When no other guest thread can run, Cemu's
  main core waits in `__OSThreadCoreIdle`, and that loop never checks `sSchedulerActive`, so
  `OSSchedulerEnd` waits for ever. Games end through the system's threads and never hit it; a test program
  does. I fixed it with a `PS5:` hunk in `coreinit_Thread.cpp`, also built into the PC driver. It is worth
  reporting upstream.
- **A fiber's first MXCSR.** A new fiber carried its creator's MXCSR. On the console that is the launch
  thread's `0x9fe0` (DAZ and FTZ), so a guest thread's first run would have had denormals-are-zero on,
  unlike the PC. A new fiber now starts with the guest cores' MXCSR: FTZ on, DAZ off unless Debug ›
  Denormals Are Zero is on. The fiber test checks it. On a Linux PC, glibc's fibers switch MXCSR too, and
  Windows fibers do not; I noted that in ARCHITECTURE §4.4.
- **The recompiler on the console.**
  - `cpu/AbiThunks.*`: thunks are made per target on first use, in 64 KiB executable chunks from
    MemMapper; `thunk_test` runs 395 checks.
  - `BackendX64.cpp`: the two call sites and the SysV entry prologue.
  - The recompiler dump is off.
  - Core thread *i* is pinned to processors 2*i* and 2*i*+1.
  - The boot log gets `jit:` lines while the program runs: the thunks, the executable bytes, the jump
    table's committed KiB, and each core's processors and MXCSR.
  - The interpreter is no longer forced.
- **CPU › Mode.** This is Cemu's own setting in Cemu's words: the game profile's CPU box, "Mode", its four
  choices and its tooltip. It is stored as Cemu's `cpu_mode` with Cemu's numbers, Auto (recommended) by
  default. `ActiveSettings::GetCPUMode` falls back to it where the PC falls back to Auto. The settings test
  holds the numbers. A new Settings category, CPU, sits between Graphics and Controls.
- **Debug › CPU Test Program** (or `testing.cpu_test=1`, with `testing.cpu=…` and `testing.cpu_test_clock=N`
  for one run) runs `/data/cemu/tests/cemu-guest-test.rpx` headless before the launcher. It writes the
  results, the clock drift and PASSED or FAILED to the boot log (`frontend/{GuestRun, GuestTestReport,
  CpuTest, HeadlessRenderer}`). Play from the launcher is not wired; game start stays M6's.
- **Checks.**
  - The host tests pass, with the new thunk and guest-report tests.
  - The PC preview passes; the new CPU and Debug screenshots are in `docs/frontend/`.
  - The title builds and links.
  - The console steps are TESTING §5.5.

## 2026-12-21 — bug hunt round 2 (M1 to M3)

Three reviews of M1 to M3 found these; I checked each against the code (with the reviewers' repros where
they had them) and fixed them. Built and host-tested only; nothing was run on a console.

- **The shared ImGui font atlas was never updated per frame** (Dear ImGui 1.92+). The renderer's atlas is
  shared by the TV and pad contexts and owned by neither, so it must go through `ImFontAtlasUpdateNewFrame`
  before each `NewFrame`: debug builds stopped at an assertion at the first frame (every PC backend and
  the launcher), release builds never freed the textures the atlas grew out of (about 64 MiB at 2160p).
  `Renderer::ImguiUpdateFontAtlas` does it with a renderer-wide count; the Vulkan, OpenGL and Metal
  renderers and the launcher call it after the font texture is built. A cross-platform fix for my own
  ImGui bump, kept minimal. The PC preview now uses an atlas made outside its contexts, as the console
  does, built with assertions on (without the update it stops at that assertion), and its bench checks
  that the atlas keeps one texture.
- **A fresh checkout could not build the driver.** `build-radv.sh`, `link-title.sh` and `bootstrap.sh`
  wanted PS5_Vulkan at `4d51a068` and an archive of PS5_Mesa `1b4286c6`, two local commits GitHub does
  not have. Everything compares trees now (`ps5/patches/*/EXPECTED_TREE`), never commit ids.
  `build-radv.sh release` builds in a worktree of PS5_Vulkan at the series' own commit
  (`.deps/work/stack/PS5_Vulkan-build`; one with uncommitted changes is refused), from PS5_Mesa at the
  series' commit, with `PS5_PAYLOAD_SDK_FORK` passed on (a clone of deps.lock's URL when there is no
  checkout), and copies the archive to `.deps/radv-release`, which `link-title.sh` prefers. Proof: in a
  scratch folder, Cemu-PS5 cloned from this repository and PS5_Vulkan and PS5_Mesa cloned from their
  GitHub mains, nothing else: the old script stopped at "PS5_Vulkan is at 7f492b4, deps.lock pins
  4d51a068"; the new one checks both series and builds the release archive (3 minutes here).
- **The RADV archive is reproducible.** Its build id (the shader cache key) was the commit id; it is the
  two trees now (Mesa's, then PS5_Vulkan's). PS5_Vulkan patch `0011` takes it (`PS5_RADV_BUILD_ID`), maps
  the checkout's paths out of the archive (`-ffile-prefix-map`), and writes a `PROVENANCE.txt` with the
  revision's tree, its own tree, the build id and the host compilers (clang 18.1.3, LLVM 18.1.3, libclc
  0.2.0, SPIRV-LLVM-Translator 18.1.0.0), without the fork's absolute path. PS5_Vulkan's `EXPECTED_TREE`
  is `4e4f173a3ff2`. The archive built in the scratch checkout and the one built here, in two different
  folders, are the same file: sha256 `54c2431e2d7f5151bd41d81bb3e06bd525ee2446b90d900623189073d4a9eb77`.
  The old archive (`5b06f427…`, in PS5_Vulkan's `.deps`) is kept. deps.lock: `PS5_MESA` and `PS5_VULKAN`
  are the commits the series give with the fixed committer (`1793ce5d`, `34ed705a`), and the bases and
  trees are named (checked against the folders).
- **Licence notices.** RADV's and PS5_Vulkan's source named commits GitHub does not have. Each is now its
  public base with this tree's `ps5/patches` applied at the build's revision, giving the named tree. RADV
  as built carries GPL-3.0 changes (HDR10 framebuffers after VLC for PS5): its licence says
  GPL-3.0 for the driver as built, its copyright names Mihawk, ZiZc3 and
  Press5elect, and the GPL-3.0 text is staged with it. Still one ZIP and its SHA256SUMS; no source archive.
- **The launcher's frame loop:** the pacing buffer is bounded and an interval is added only after a frame
  got an image (a run of failed acquires wrote past it); the font texture's upload buffer is freed again
  after a new swapchain (it stayed: 64 MiB at 2160p), and the record and descriptor set the shutdown left
  are freed; a texture whose creation fails is refused (nullptr) instead of handed out broken; the new
  display surface is made before the old one is destroyed; the last pacing window's frame count was
  always 0; VRR reads "not tried" unless the driver took the 119.88 Hz mode.
- **Metal** (macOS debug): the ImGui backend is shut down in each context and clears the io's fields, so
  1.93 does not assert in `DestroyContext`. Not built here.
- **Write count:** whether a descriptor is a regular file is found once (at open, or at its first write)
  instead of with an `fstat` at every write; forgotten when it is closed (`--wrap=close`) or its number
  is taken by a socket or a pipe (`--wrap=socket`, `--wrap=pipe`). Sockets and pipes still do not count.
- **GuestMapper:** the skip over space someone else holds doubles at each miss, and a hint the kernel
  moved up marks all the space below where it went; 64 MiB held after guest memory stopped a fiber stack
  before. The mock has the kernel's model too (PROBE.md), and the test runs on both.
- **Diagnostics:** `ps5_title_breadcrumb` and `ps5_title_thread_named` are defined (as Crux2 does), so
  RADV's start-up steps reach the boot log as `radv: ...` lines and the driver's recording thread gets a
  signal stack. `RadvEnv.h` describes the disk cache as the multipart database it is.
- **For the owner:** `../PS5_Vulkan` (`cemu-ps5` at `4d51a068`) is one patch behind the series' tree.
  `git am ps5/patches/PS5_Vulkan/0011-*.patch` there, or `PS5_VULKAN_DIR=.deps/work/stack/PS5_Vulkan-build`
  (its `build/host/ps5-native-tool` and `runtime/libc.prx` copied from `../PS5_Vulkan`, which 0011 does not
  change), before `ps5/tools/build.sh`. I did the second here and did not touch `../PS5_Vulkan`'s branches.
- **Checks.** `ps5/tests/run-host-tests.sh` passes (mapper 272 checks, write policy 34); the PC preview
  runs (shots and bench: 0 allocations a frame, one atlas texture kept; the screenshots differ from the
  committed ones by at most 14 levels in about 200 pixels, the atlas' layout with Cemu's default font in
  it as on the console); `PS5_RELEASE=1 ps5/tools/build.sh` passes from the committed tree (eboot.bin
  39,970,053 bytes, the release check passes); the PC core build compiles as before (only the wx link
  fails).
- **Commits:** `841df9a0` (stack), `6d2d9d71` (atlas, Metal), `62f89ecd` (launcher), `1cd0f3c9` (write
  count), `272457ae` (mapper), `5d990cde` (diagnostics), `8af0273d` (notices), `73b3caec` (link line),
  and this documentation commit.
- **Left for round 3:** the RADV archive's reproducibility is shown on one machine in two folders, not
  across machines with other host compilers (PROVENANCE names them); a descriptor closed inside a system
  library and reused by something other than a socket or a pipe keeps what was known of it; the VRR
  question in RISKS R05b.

## 2026-12-21 — 120 Hz output and VRR (a correction to M3)

M3 said 119.88 Hz is not offered, because the driver listed 59.94 Hz modes only. I was wrong: the driver
lists them only because the title never asked for more. PS5_Mesa's WSI (`wsi_common_videoout.c`, in the
RADV archive I link) opens VideoOut in its 119.88 Hz mode when the title's `param.json` declares it
(`attribute3` bit 0x40; mine is 0x80040, the same as Crux2's and OGBox's) and the TV takes it. Crux2 and
OGBox run at 120 Hz on the console this way. I built it with Crux2's switches, as OGBox carries them.
Nothing was run on a console: all of it is built only, and the 120 Hz acceptance is TESTING §5.1b step 6.

- **Settings › Graphics**, written in Cemu's style (the inventory baseline is blessed for these two
  additions only):
  - **Refresh Rate** (`Display/RefreshRate`): 60 Hz (recommended), 120 Hz. "Sets the refresh rate of the
    picture sent to the TV. 120 Hz requires a TV that supports it; holding L1 and R1 while Cemu starts
    switches back to 60 Hz."
  - **Variable Refresh Rate (VRR)** (`Display/VariableRefreshRate`): Disabled, Enabled. "When enabled, the TV
    shows each frame as soon as it is ready instead of at the next fixed refresh. Only applies at 120 Hz on a
    TV that supports VRR."
  - Both take effect at the next start. 60 Hz stays the default: it is the Wii U's own TV rate.
- **At start, before the renderer is made** (`vulkan/Refresh.cpp`, called from `frontend/LauncherDisplay.cpp`;
  VideoOut opens at the first question about the display's modes and keeps its rate for the life of the
  title):
  - at 60 Hz I set `PS5_VIDEOOUT_59HZ=1` and `PS5_VIDEOOUT_PARAM_JSON=/dev/null`, so the output is never put
    into the fast mode;
  - at 120 Hz I set `PS5_VIDEOOUT_PARAM_JSON` to the title folder's `sce_sys/param.json` (a title started
    outside its sandbox does not see `/app0`), and `PS5_VIDEOOUT_VRR=1` when VRR is enabled;
  - each choice goes to the boot log, with `attribute3` as the driver will read it.
- **VRR needs the title's hook.** The driver calls `sceVideoOutVrrUnpegFromFixedRate` through a weak hook,
  `ps5_title_videoout_vrr_unpeg`, because not every firmware exports it. The link makes an undefined weak
  reference null, so without the hook VRR would always be refused. The title now defines it and finds the
  function while it runs, by name or NID `T4ucGB8CsnM` (`sys/SystemModules.cpp`: Crux2's `PS5SystemModules`,
  as OGBox carries it).
- **L1 and R1 at start.** I open the pad hub before the renderer and read it for up to half a second, until
  a controller answers. If L1 and R1 are held, Refresh Rate is saved as 60 Hz, this start already runs at
  60 Hz (Crux2 reads them in its first frames, so its fix waits for the next start), and the launcher says
  "L1 and R1 were held at startup, so the refresh rate is set to 60 Hz." once the splash is gone.
- **The display** (`vulkan/Display.cpp`): it takes the 119.88 Hz mode when 120 Hz was asked for and the
  driver lists it, and 59.94 Hz otherwise (logged with the reason it can see). The boot log's
  `display: refresh rate:` line says whether 120 Hz was asked for, declared and granted, the actual rate,
  and the driver's VRR answer (`on`, `refused`, `not tried`).
- **Pacing.** The launcher runs at the display's rate, so at 119.88 Hz it draws 119.88 frames a second. The
  frame-interval lines are measured against the actual rate (`display: first 600 frames at 119.88 Hz (8.34
  ms a refresh)`, late meaning more than one and a half refreshes), and the self-test's rate check is
  relative to it (95% to 102%: 57–61 fps at 59.94 Hz, 114–122 fps at 119.88 Hz). For emulation,
  `ps5::vulkan::SetGuestPacing(guestHz)` asks VideoOut to hold each guest frame for the right number of
  refreshes (`wsi_videoout_set_flip_rate`, a weak reference like `wsi_videoout_take_wait_stats`): a 59.94 Hz
  guest gets two refreshes at 119.88 Hz and one at 59.94 Hz, as in Crux2's `PS5Pacing::PlanFor`. M4 and later
  must call `SetGuestPacing(59.94)` (or the guest's measured vsync rate) once the game's swapchain presents,
  and `SetGuestPacing(0)` when the launcher is back. The launcher does not call it.
- **Self-test and capability dump**: `selftest: display` checks that the surface's rate is the one asked for
  and granted, and logs the refresh-rate line; `capabilities.txt` has a `refresh rate:` line under `display`.
- **Harness switches** for one run: `testing.refresh=60|120` and `testing.vrr=0|1`.
- **Checks.** `ps5/tests/run-host-tests.sh` passes, with a new `refresh` test: the `attribute3` reading
  against the driver's, my own `param.json`, and the flip plan. The settings inventory has 11 settings. The PC
  preview runs (new screenshots: `frontend/settings-graphics-refresh.png`, `settings-graphics-vrr.png`,
  `home-start-notice.png`; `settings-graphics.png` redone). The release build passes from a clean tree.
- **Not changed.** `param.json`'s `attribute` stays 0. Crux2's and OGBox's is 0x20000000, the HDR10 type
  gate (the driver's comments); 120 Hz does not need it.
- **What I can't see from the title.** The driver's own reason for not taking 119.88 Hz (the TV refused
  it, or the TV kept refreshing at 60 Hz and the driver put 59.94 Hz back) goes to its standard error, which
  only klog gets. The boot log shows the outcome (granted or not) and the measured frame intervals.

## 2026-12-21 — the home-screen icon and the name CEMU

- `ps5/sce_sys/icon0.png` (512x512): the icon as I asked for it on the home screen: a dark tile, a pink
  rounded square and the white lowercase "cemu" (Nunito Bold). Drawn after my photo of the home screen,
  since no original file exists yet; an original file replaces it as supplied. The release check's
  placeholder warning is gone.
- The display name (`param.json` en-US `titleName`) is `CEMU`, in capitals, as on that photo.

## 2026-12-21 — M3 built: RADV on Mesa main, the display, the launcher on Cemu's VulkanRenderer

I built M3 and checked it on the host. Nothing was run on a console, so everything console-side below is
built only, and the M3 acceptance (TESTING §5.1b) is open.

- **Driver.** I merged Mesa main `a9441627c9a2` (2026-12-21) into PS5_Mesa `cemu-ps5-nightly` as
  `1b4286c66ca0` (parents `f2093550c27`, `a9441627c9a2`; no conflicts). The series is regenerated:
  `ps5/patches/PS5_Mesa` 0001–0024 gives tree `ced7f0a8adf6` on BASE, and `ps5/patches/PS5_Vulkan` 0001–0010
  gives PS5_Vulkan `4d51a068a41d` (tree `ab13df26f2d3`). `ps5/tools/build-radv.sh` is new: `check` applies
  both series on their bases and compares the trees and the `deps.lock` pins; `release` builds the archive
  through PS5_Vulkan. The RADV release archive's sha256 is
  `5b06f427710966c7f55022d59572a3b94213f78e49151586c9b0b1912d1068f1`.
- **Dear ImGui 1.89.5 WIP → v1.93.1** (`1ddd7ee1`) for every target: the Vulkan, OpenGL 3 and Metal
  backends, `imgui_extension` (NavInputs → `AddKeyEvent`), the software keyboard, the shader-cache screen and
  the preview. The Vulkan backend now honours `VtxOffset` (the launcher's large draw lists need it).
- **Vulkan on the console.** Cemu's loader takes RADV's `vk_icdGetInstanceProcAddr`; `VK_KHR_display`
  surfaces at 2160p, 1440p and 1080p at 59.94 Hz, FIFO; a new surface when the mode changes (R05). The driver
  cache is `/data/cemu/cache/radv` with the effective group fixed; the Vulkan pipeline cache file is not
  kept (RADV's cache holds the shaders); 3 pipeline and 2 shader compile threads.
- **The launcher on the display.** `frontend/LauncherDisplay` constructs Cemu's `VulkanRenderer`, opens the
  pad hub and runs the launcher until Quit, with textures through Cemu's ImGui Vulkan backend
  (`vulkan/RendererAccess`, `LauncherTextures`). The boot log gets the mode, the frame-interval spread every
  600 frames (min, median, p99, max, late, fps, and the driver's wait counts) and direct memory every 60 s.
  The platform self-test adds display checks (rate, a 2160p → 1080p → 2160p cycle, memory).
- **Settings, in Cemu's style.** Graphics › Display Resolution (2160p (recommended), 1440p, 1080p) and
  Debug › Capability Dump (`capabilities.txt`, written only when it changes). The categories follow Cemu's
  order. Harness switches: `testing.capability_dump=1`, `testing.display=…`, `testing.seconds=N`,
  `testing.screenshot=1`; `ps5/tools/run.sh --fetch NAME` fetches a file of the title folder.
- **Commits** (cemu-ps5): `2d9bfce7` (driver), `31998956` (ImGui), `1ce0842c` (Vulkan), `34cc9310`
  (launcher on the display), and this documentation commit. PS5_Mesa `1b4286c6`; PS5_Vulkan `4d51a068`.
- **Checks.** `ps5/tests/run-host-tests.sh` passes (settings inventory now 9 settings, init drift checked);
  the PC preview runs (0 allocations a frame on Home, 0.05 ms); the PS5 build links.
- **Gaps I found.**
  - RADV's `u_dl.c` makes the eboot import `dlopen`/`dlsym`/`dlclose`/`dlerror`; Cemu's own code does not.
    Mesa, not the title, should drop them on the PS5 (a PS5_Mesa fix).
  - Mesa's shader cache on the console is the single-file database, written with `fwrite`: the write
    accounting counts it (`driver cache`). There is no mmap index to account for.
  - Cemu's RADV workaround for one title is under `BOOST_OS_LINUX` only, so it is not active on the PS5.
  - Cemu's vsync value 3 (driver vsync) is not hidden yet; the launcher does not offer the vsync setting.
  - The driver keeps the VideoOut buffers of a mode left behind registered until the process ends.

## 2026-12-21 — bug hunt round 1 (M1 and M2)

Three reviews of M1 and M2 found these; I checked each against the code (several with the reviewers'
host repros) and fixed them. Built and host-tested only; nothing was run on a console.

- **Crash: guest memory's address space was never reused** (`memory/GuestMapper`, `fiber/FiberPS5`).
  The hint only grew, so each guest thread's fiber stack (64 KiB + 2 MiB, reserved and given back) and
  the jump table at each boot used space up: after about 29.5k guest threads, or sooner with the
  platform heap's 16 GiB at `PS5_HEAP_HINT` (128 GiB) in the way, `Reserve` failed and the fiber
  aborted. A hint the layer refused (it then places the range from 16 GiB) climbed 1 GiB a try from
  there and never got back above 64 GiB. Now:
  - the hint is the lowest gap between the live reservations, so space given back is used again;
  - the high GPU window and the heap's range (the header's, and `ps5_heap_stats`') are kept clear;
  - nothing is asked for below 64 GiB; a hint the layer will not give marks that space held by
    someone else (the marks are dropped when no gap is left without them);
  - FiberPS5 keeps up to 8 stacks given back, committed, for the next guest threads;
  - a commit the layer fails part of the way is rolled back (`ps5_vrange_decommit` for the units it
    backed); a decommit goes unit by unit so the table stays true when the layer fails part of the way.
  The mock now places ranges as the layer does (PROBE.md "Virtual space"), and `mapper_test` and
  `fiber_test` reproduce both causes (the old mapper fails 10 of the new checks).
- **`exit()` called the libc's exit** (`diag/crash.cpp`): SIGSYS on the console, and atexit/static
  destructors with live threads (a joinable `std::thread` → terminate → a core dump on the NVMe). The
  `exit`/`_exit`/`_Exit` wraps now report, flush (exit only), `sceSystemServiceLoadExec("exit")` and wait,
  as `catchReturnFromMain`. `abort` keeps the libc's.
- **NVMe writes at every start.** `title_list_cache.xml` was rewritten at each start with a game: a
  `PS5:` hunk in `StoreCacheFile` skips the write when the serialized list is the file byte for byte.
  main now calls `HeadlessShutdown`, which joins the refresh thread first (`CafeTitleList::JoinRefresh`,
  `PS5:`), so no torn `__tmp` file is left. `ActiveSettings::SetPaths` made and deleted a test file in
  three folders at every start: on the PS5 only at a first start (`PS5:` hunk).
- **Write accounting** put every settings and title-cache save under "other" (the temporary names); the
  test asserted that. Fixed, and `fputc`, `putc_unlocked` and `fputwc` (all imported: fmt, libpng, zstd,
  curl, Mesa) are wrapped and counted.
- **A test run's boot log was lost on a hang or kill**, and the harness fetched the previous run's. main
  streams the log to the file right after it takes the request (and after the settings are read when
  Boot Log is Always); `run.sh` deletes the console's old logs before the launch and symbolises with the
  ELF whose identity `dist/` holds.
- **CemuLibrary:** `Scanning()` is true while a rebuild is pending; `Describe()` copies under the lock.
- **Build integrity:** the pinned SDK is exported and the toolchain refuses another revision; PS5_Vulkan
  must be at its pin (and clean under `PS5_RELEASE=1`), and its real HEAD is recorded; the deps' stamps
  hold the SDK revision and a flags hash; `build-identity.txt` is put in place only after the link; the
  release check refuses an identity with uncommitted changes or another revision, allows only an exact
  list of paths and pins the logo's sha256; a placeholder icon is a warning; the build date is the
  commit's, the link runs with `LC_ALL=C`, and the placeholder icon needs no host font;
  `check-sources.sh` compares tags exactly.
- **Settings test:** a choice name changed at an index fails until blessed (saved values would flip).
- **Next-start settings** (`nextStart`) are shown as Cemu shows them: Cemu's tooltip line "A restart will
  be required for any changes to take effect" under the focused row's description, and once one is
  changed, a restart mark on the row and Cemu's "Cemu needs to be restarted for the changes to take
  effect." as the status line (both word for word from `GeneralSettings2.cpp`). Boot Log's description
  says what Always does now (baseline blessed for that).
- **UploadLogo** re-uploaded an empty header every frame when the large logo could not go up: the two are
  tracked apart, and one the host refuses is given up after three tries.
- **Smaller:** a fiber thread's signal stack is freed when the thread ends; the clock's readers yield
  every 64 spins; the licence notice offers the corresponding source at
  `github.com/Press5elect/Cemu-PS5` at the exact revision, as releases ship one ZIP and `SHA256SUMS` with
  no source archive (GPL-3.0 §6(d), MPL-2.0 §3.2).
- **Upstream files touched (`PS5:`, behind `__PROSPERO__`):** `TitleList.{h,cpp}`, `ActiveSettings.cpp`.
- **Verified.** `ps5/tests/run-host-tests.sh` passes (mapper 256 checks, fiber 28, write policy 23,
  clock, settings, init drift). The PC preview runs (`settings-debug-restart.png` added; 0 settings
  writes while browsing, 1 after leaving; 0 heap allocations in steady frames). PS5: the libraries were
  rebuilt (the new stamps), and the title built, linked (`eboot.bin` 39,627,717 bytes) and packaged;
  the ELF has the new wraps and no `exit` import. `PS5_RELEASE=1 ps5/tools/build.sh` from the committed
  tree is run after this entry is committed (its identity goes in the next entry that records a run).
- **Left for round 2.**
  - Every fix here is unproven on a console (TESTING §5.1a still open), the core's shutdown at exit
    (`CafeSystem::Shutdown` headless) above all.
  - A hint the layer will not give marks the whole span asked for as held (the layer does not say how
    much is held): a little space is lost per collision, and found again when no gap is left.
  - `fputc`/`putc_unlocked` count with an `fstat` per call on a descriptor `open`/`fopen` did not note.
  - The platform-layer gaps of the M2 entry remain (no bulk commit; the decommit re-protect; the layer's
    placement avoids only the first GPU window); the Vulkan `dlopen` path is M3's; `icon0.png` is still
    the placeholder until the owner's art is there.

## 2026-12-21 — M2: platform layer and the core started headless (built only)

- **Upstream check.** Cemu `main` is still `2a7f632d` (the `deps.lock` pin): nothing to merge.
- **What.** I replaced M1's stand-ins and started Cemu's core without a window:
  - memory: `memory/GuestMapper` under `MemMapperPS5`.
    Reservations go from 64 GiB up, outside both GPU windows and below 1 TiB. A per-page table corrects
    the layer's re-protect of a partly decommitted 64 KiB unit. Executable memory comes from
    `ps5_exec_allocate`;
  - fibers: an assembly switch (`fiber/FiberContext`). Stacks are 2 MiB of direct memory above a
    reserved guard unit, and the fiber threads have their own signal stacks;
  - clocks: Crux2's TSC clock (`sys/clock`), with `clock_gettime` wrapped for the whole title.
    `HighResolutionTimer` counts nanoseconds from it. `PPCTimer` takes the kernel's reported rate;
  - MXCSR: a guest core sets FTZ and clears DAZ, as on the PC. Debug > Denormals Are Zero is the A/B
    switch;
  - paths: `/data/cemu` (`config/`, `cache/`, `mlc01/`, `games/` as the default game folder; `keys.txt`
    is supplied by the user). The title folder is Cemu's data path, and umask is 0;
  - write policy: the bytes written to storage are counted by writer through link wraps and logged at
    exit. The boot log is no longer written at every exit. It is written only when Debug > Boot Log is
    Always, a test run asks for it, the start or self-test fails, or the title crashes;
  - log sink: Cemu's `cemuLog` lines go into the boot log (`cemu:`). There is no `log.txt`;
  - `frontend/Init.cpp` follows `CemuApp::OnInit` and `CemuCommonInit` step by step, through
    `CafeSystem::Initialize`, the title list (from `games/` and mlc01) and the save list.
    `check-init-drift.py` checks the order;
  - the launcher's settings are a child of Cemu's config in `settings.xml`. The boot's launcher check now
    gets `CemuLibrary`'s real rows;
  - Debug settings (Cemu's style): Boot Log, Platform Self-Test, Denormals Are Zero. `ps5/tools/run.sh
    --setting testing.selftest=platform` asks for the same switch for one run (`test-run.txt`, which the
    title deletes after reading it).
- **Upstream files touched (`PS5:`, behind `__PROSPERO__`):** `HighResolutionTimer.cpp`, `PPCTimer.cpp`,
  `coreinit_Thread.cpp`, `CemuLogging.cpp`, and `src/util/CMakeLists.txt` (sources).
- **Verified.** `ps5/tests/run-host-tests.sh` on Linux passes. It covers clock (10 cases, TSan for
  threads), mapper (117 checks), fiber (10⁶ switches, about 15 ns a switch on this PC; 26 checks), write
  policy, the settings inventory (7 settings) and init drift. The PC preview still runs (0 settings
  writes while browsing, 0 heap allocations in steady frames). PS5: built, linked and packaged. Nothing
  was run on a console, so the M2 console acceptance (TESTING §5.1a) is open.
- **Not done.** The ImGui bump to 1.93.1 (the newest tag). Since 1.91.4 `ImTextureID` is `ImU64` by
  default, which clashes with Cemu's own `using ImTextureID = void*` in `Renderer.h`. Since 1.92 fonts
  and textures go through the new texture system, which Cemu's three backends (`src/imgui/`) predate.
  Upstream Cemu is still on 1.89.5, and the bump would touch about 17 upstream files and every later
  merge. It needs its own task, with the display (M3) there to test it.
- **Platform-layer gaps found (for the PS5_PayloadSDK fork):**
  - there is no bulk commit: MEM2 (1 GiB) is 16,384 unit commits;
  - `ps5_vrange_decommit` re-protects a partly covered unit's decommitted pages with the unit's last
    protection, not "no access";
  - the placement avoids only the first GPU window;
  - there is no write-accounting hook;
  - the stand-ins in `sys/compat.cpp` (`timegm`, `pipe2`, `sendmmsg`, `recvmmsg`, `pathconf`) remain.

## 2026-12-21 — F-M1: the launcher's main interface

- **What.** A controller-driven launcher in `src/platform/ps5/ui/` (Home grid 6x2 with info panel, Library
  list, Settings > Interface, About, Game Information, context and main menus, DualSense hint bar), drawn
  only into ImGui draw lists. Cemu's ImGui 1.89.5 is used as pinned (the bump stays with M2). Font: Nunito,
  pinned in `deps.lock` (`NUNITO_COMMIT`), static instances made by `ps5/tools/make-fonts.sh`; Lato is the
  fallback. The logo is the owner's image, scaled only. See `FRONTEND.md`.
- **Console side.** `CemuPS5Ui` is linked into the title; `frontend/CemuLibrary` (rows and artwork from
  `CafeTitleList`) is compiled and linked, and runs from M2. The boot now sets the launcher up from
  `resources/` and draws 120 frames into draw lists nobody shows. It logs `launcher:` lines and writes
  nothing. `package.sh` adds `resources/fonts/` and `resources/ui/cemu-ps5-logo.png`; `components.json`
  adds Nunito and Lato.
- **Verified.** PC preview (`ps5/tests/ui-preview/`, software rasteriser, made-up titles): every screen
  drawn, 0 settings writes while browsing, 0 heap allocations in 2000 steady frames, 0.05 ms a frame of UI
  code. PS5: `ps5/tools/build.sh` builds, links (`eboot.bin` 39,561,109 bytes) and packages. Not run on the
  console. Play is shown disabled (games start at F-M4/M6).

## 2026-12-21 — RADV on Mesa nightly; frontend audit; logo

- **Driver.** PS5_Mesa main's two newest commits (`0a89f373`, `25771336`, Mihawk, 2026-12-18: GC 10.1.3
  NGG/compute-GS faults, refused pipelines on upload failure, GS scratch in VRAM) ported onto the driver
  series (`fb7307639eb9`), then upstream Mesa main `116fd763a9c3` (freedesktop.org, 2026-12-20) merged in:
  `f2093550c272`, Mesa 27.0.0-devel. 21 files conflicted; every PS5 behaviour was kept on upstream's new
  code; five judgement calls are marked `/* PS5 merge 2026-12-21 */` (gfx preamble compiled out on PS5; a
  compute pipeline without a binary fails as out of device memory; shader-object keys carry upstream's new
  depth/stencil/sample state; sparse address space = min(upstream, PS5 cap); render-pass resume skip
  combined with the PS5 compute split). Release and debug archives build. `ps5/patches/` reproduces
  PS5_Mesa and PS5_Vulkan from their GitHub bases (tree hashes checked).
- **Title.** Relinked against that archive: `eboot.bin` 39,223,223 bytes, RADV `f2093550c272`. The new
  driver imports `isatty` (platform layer) and `pathconf` (`sys/compat.cpp`); both are bound.
- **Status.** Build verified only. **The first console run of this driver is a cold shader cache start**
  (Crux2's `mesa-27/HOLD` records a GPU hang on a cold-cache start after an earlier Mesa refresh).
- **Frontend.** Audit `research/07-frontend-audit.md`: Dear ImGui inside Cemu's renderer (Q4 decided), one
  renderer at a time (ARCHITECTURE §4.6 revised), library from `CafeTitleList`/`meta.xml`/the game's own
  `meta/iconTex.tga`; no genre or description (Cemu has none). The logo art is `ps5/art/cemu-ps5-logo.png`,
  used as supplied.

## 2026-12-21 — M1: the title builds, links and packages (not run)

**What was built.** `ps5/tools/build.sh` makes `dist/PPSA99250/` from this tree: a signed `eboot.bin`
(38,726,087 bytes; `ps5-native-tool self --inspect`: integrity valid), `sce_sys/param.json` (PPSA99250,
"Cemu"), a **placeholder** `sce_sys/icon0.png` (gradient and "CE", until the owner's art is in
`ps5/sce_sys/icon0.png`), `sce_module/libc.prx` (checked against PS5_Vulkan's manifest),
`build-identity.txt`, `LEGAL.txt`, `NOTICE.txt` and `licenses/` (22 parts, 25 files; the release check
passes). The whole core is linked (every Cemu archive, RADV whole, the libraries); M1's `main` logs the
build identity, the pins, the platform state and the MXCSR of the main and of a new thread, hides the
splash, forces the interpreter, and exits through `sceSystemServiceLoadExec("exit")`. The core is not
started (its init is linked and its address logged; M2 runs it).

**Pins** (`ps5/deps.lock`): Cemu `2a7f632d`; payload SDK `88d6e41e`; PS5_Vulkan `cffc8db7` (local branch
`cemu-ps5`); PS5_Mesa `fb7307639eb9` (local branch `cemu-ps5-gs`: `c9a92597` with PS5_Mesa main's
`0a89f373` and `25771336`), RADV archive sha256 `5a11fb1f…`; zstd 1.6.0, fmt 12.2.1, pugixml 1.16, glm 1.0.3,
libpng 1.6.59, glslang 16.7.0, Boost 1.93.0, OpenSSL 3.6.5 (4.x exists; the 3 series kept), curl 8.24.0.
**zlib is held at 1.3.1**: the RADV archive is linked whole and carries Mesa's zlib 1.3.1 subproject, so
the title's headers are built at that release and its own `libz.a` is not linked (1.4 when PS5_Mesa's
wrap moves).

**How the link is made.** PS5_Vulkan's `tools/radv-link.sh` recipe, with `ps5/link/cemu-title.ld`
(`__executable_start`, `__bss_start`, `__bss_end`). LLD 18 (the host's) works: `--no-dynamic-linker`
leaves weak references nothing defines (Mesa's dispatch tables, zstd's trace hooks, `_ZTH*`) null
instead of importing them (Crux2's link does the same; `-z nodynamic-undefined-weak` is passed for newer
LLD and LLD 18 warns about it). No LTO on PS5, so the archives hold objects whose TLS can be checked:
every archive has emulated TLS only (no `.tdata`/`.tbss`, no `__tls_get_addr`). The link refuses an
import only libkernel_sys's or libScePosixForWebKit's stub defines (none left).

**Libc gaps found** (link errors, or imports no module a title loads exports):
- bound to the platform layer's existing `ps5_` functions, which the recipe leaves unbound:
  `gethostbyaddr`, `if_nametoindex` (Cemu nsysnet, curl), plus the rest of `ps5platform/libc.h` the SDK
  pin has (`getcwd`, `realpath`, `sysconf`, the affinity calls, `statfs`, `umask`, `pthread_exit`, …);
- title stand-ins in `src/platform/ps5/sys/compat.cpp`, **to move to the platform layer**: `timegm`
  (Cemu CafeSystem), `pipe2` (curl), `sendmmsg`/`recvmmsg` (OpenSSL datagram BIO), `pathconf` (libc++
  `std::filesystem`); each is built on functions the SDK's libkernel stub exports;
- `fnmatch` (curl): curl is built with its own matcher (`HAVE_FNMATCH=OFF`);
- from Cemu's PC frontend: `requireConsole` and `g_isGPUInitFinished` (`frontend/Globals.cpp`).

**Upstream files touched** (each change marked `PS5:`, the PS5 test before any BSD test): `CMakeLists.txt`,
`src/CMakeLists.txt`, `src/Common/CMakeLists.txt`, `src/util/CMakeLists.txt`, `src/Common/platform.h`,
`src/Common/precompiled.h`, `src/Common/GLInclude/GLInclude.h`, `src/Common/GLInclude/glFunctions.h`,
`src/Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h`, `VulkanRenderer.h`, `VulkanRenderer.cpp`,
`src/gui/interface/WindowSystem.h`, `src/util/helpers/helpers.cpp`; new `CMakePresets.json`.

**Verified.**
- Build verified (PS5): `cmake --preset ps5-release` configures with no X11/GTK lookup; all 367 objects
  compile; `link-title.sh` links and signs; `package.sh` and the release check pass
  (the build logs are kept outside the tree).
- Build verified (PC, partly): with host packages and no vcpkg, `ENABLE_WXWIDGETS=OFF` and SDL, cubeb,
  Discord, HID, Bluetooth, Wayland, gamemode and libusb off, every core library compiles (443 objects:
  CemuCafe, CemuCommon, CemuUtil, CemuConfig, CemuAudio, CemuInput, CemuComponents, CemuResource,
  imguiImpl, with the Xlib/OpenGL paths the guards keep).
- **Not verified:** the `pc-release` preset (vcpkg is not set up here, and no wxWidgets 3.3); the PC
  executable (`CemuBin` cannot link without wxWidgets, as upstream; the host's glslang package also lacks
  SPIRV-Tools' link order). **Nothing is Runtime verified or Hardware verified: the title has not been run
  on a console.**

**Open.** `FiberPS5` is a placeholder that stops the title with a log line; `MemMapperPS5` reserves and
commits but refuses executable memory; the core is not started (M2). Libzip and RapidJSON are not
cross-built (only the wxWidgets GUI uses them). The display (the `VK_KHR_display` surface) is M3.

## 2026-12-21 — Title ID chosen, M1 started

- Q1 answered: title ID **`PPSA99250`**. It was checked unused in ProsperoStore's catalog (327 IDs) and
  RecompStore's catalog (338 IDs, updated 2026-12-09), and against the owner's titles.
- Pins re-checked: upstream Cemu `main` is still `2a7f632d`; the six forks are unchanged since 2026-12-20.
  The port follows upstream's nightly line (`main`), not tagged releases.
- M1 (native PS5 build) started.

## 2026-12-20 — M0 research phase complete

**What was done**

- Five research reports in `research/`:
  1. audit of the owner's PS5 projects;
  2. upstream Cemu architecture;
  3. fork investigation;
  4. Vulkan/RADV feasibility;
  5. PPC JIT feasibility.
- Architect's review, spot-checked against the source trees:
  - `ms_abi` was re-tested on `x86_64-sie-ps5` and is rejected;
  - the MXCSR code and the console default were checked;
  - the exec-memory APIs were checked at their call sites;
  - the Mesa series bases were checked;
  - the libretro lifetime commits and upstream state-reset commits were checked;
  - ZArchive's licence is MIT-0;
  - the imgui submodule is 1.89.5 WIP;
  - the MPL files carry no "Incompatible With Secondary Licenses" notice.
- Produced `FEASIBILITY.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `RISKS.md`, `TESTING.md`, `OPEN-QUESTIONS.md`
  and this file. No code, no build, no console run.

**Verdict:** feasible. Start from upstream `main` in a fork that keeps its history. PS5 code goes in
`src/platform/ps5` and `ps5/`, with about 25–30 guarded upstream files.

**Decisions taken (details in FEASIBILITY/ARCHITECTURE):**

- MXCSR: PC parity. IEEE on host threads; FTZ on and DAZ off on guest cores; A/B test setting.
- Exec memory: `ps5_exec_allocate` only, with no HEN JIT path.
- Mesa base: PS5_Mesa `25771336` plus the PSSwanStation/PSFlycast 0001-0020 series, then a newest-main
  refresh. Every new pin is gated on a cold-cache start.
- In-process multi-title with libretro's lifetime fixes, rather than an app restart per game.
- ImGui frontend (pending Q4).
- GamePad: upstream swap mode by default; composite layouts opt-in.
- Interpreter before JIT (M4a/M4b).

**Pins recorded (2026-12-20)**

| Item | Revision | Date | Source |
|---|---|---|---|
| Cemu upstream `main` | `2a7f632d26fb1e3d02a07d6a8055c1bb2a391c13` (`v2.6-438`) | 2026-12-17 | `git ls-remote` 2026-12-20 |
| PS5_PayloadSDK `main` | `88d6e41ec7ee7e76d871ff14cd78b5cc4c8e5989` | 2026-11-17 | `git ls-remote`/fetch |
| PS5_Vulkan `main` | `7f492b4c6f67a4e8c8c67a4272cfeef22abea9cc` | 2026-11-10 | same |
| PS5_Mesa `main` | `25771336e69cad54f8d8a6dacdfa198fd00cf9a9` (2 GS fixes over `75238ae4`) | 2026-12-18 | same |
| Mesa PS5 series | PSSwanStation `ps5/patches/PS5_Mesa/0001-0020`, `BASE 75238ae4db32` → `c9a92597421d`; PSFlycast `EXPECTED_TREE cb09c334` | 2026-12-15/16 | local checkouts |
| PS5_VulkanTemplate `main` | `91179df760df1e6c6f2d4d172bc435319d79ff3c` | 2026-10-10 | fetch (PSWin names `b577e950`: Q13) |
| Upstream Mesa `main` | not reachable from the sandbox | — | UNKNOWN |
| Cemu submodules | imgui `f65bcf48` (1.89.5 WIP), ZArchive `d2c71773` (MIT-0), Vulkan-Headers `01393c3`; glslang vcpkg 15.1.0 | — | `git submodule status`, `vcpkg.json` |
| Forks | Cemu-nx `b8c55be8`; cemu-libretro `fb16de3f`; SSimco android `7c2324ed` | — | remotes |

**Next step:** M1 (native PS5 build), task 1 onward in `ROADMAP.md`. First, the owner answers Q1 (title ID)
and Q4 (UI toolkit). M1 can start with a placeholder ID.
