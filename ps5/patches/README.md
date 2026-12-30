# Patches to the PS5 stack Cemu-PS5 is built on

Cemu-PS5 links RADV (Mesa's Vulkan driver) built by PS5_Vulkan from PS5_Mesa. The
revisions it is built from are not on those projects' GitHub repositories, so they are
kept here, as commits on top of a revision each repository has (`BASE` in each folder),
in `git format-patch` form. Applied in order with `git am`, they give exactly the tree
the title is built from.

| Folder | Repository and base | Gives |
| --- | --- | --- |
| `PS5_Mesa/` | [mihawk-99/PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa) at `75238ae4db32` | tree `879149365d23` (commit `796b8b4d3b2d` with `build-radv.sh`'s fixed committer; my `ed182887a7e4` holds it as merges): see below |
| `PS5_Vulkan/` | [mihawk-99/PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) at `7f492b4c6f67` | tree `799ebcc4ddee` (commit `f5f17b5ed13b`): its RADV pin moved to the Mesa revision above, the payload SDK pinned at `3345cde` (upstream's v0.45), Mesa's `amd-options`; `0011`: the build id from `PS5_RADV_BUILD_ID`, paths under the checkout mapped out of the archive, a `PROVENANCE.txt` with the trees, the build id and the host compilers and without the fork's path; `0012`: the RADV pin moved to `e88601f6ac91` (the Mesa tree after `0025`); `0013`: moved to `7f4afa4dc0bc` (the Mesa tree after `0026`); `0014`: moved to `529a0a97ab0c` (the Mesa tree after `0028`); `0015`: moved to `9d45310b11d6` (the Mesa tree after `0030`); `0016`: moved to `e0aaab97d92a` (after `0032`); `0017`: moved to `4e3d34461986` (after the new `0005`); `0018`: moved to `22f8c2f9ff6e` (after `0033`); `0019`: moved to `77828b1a4cf2` (after `0034`); `0020`: moved to `a098a0dd39f1` (after `0036`); `0021`: moved to `ed182887a7e4` (the whole series) |

`PS5_PayloadSDK/` is applied by `ps5/tools/setup-sdk.sh` to the pinned revision when it installs the SDK, and its digest is
in the SDK's stamp. `0001`: the number of the title heap's arenas set at run time (from my RPCS3 port). `0002`:
the heap's mapped bytes without the count of its blocks that `ps5_heap_stats` makes with the heap locked. `0003`:
memory committed 2 MiB or more at a time in blocks of 2 MiB, which can have large pages (tests in the patch).

`PS5_Mesa/`:

- `0001`-`0020`: PSSwanStation's driver series but for `0005`
  (PS5_Mesa main of 2026-11-17, Mesa 27.0.0-devel, with Crux2's RADV patches, OGBox's
  HDR10 framebuffers and OGBox's `0025`, Mesa main merged up to `05eb1dc97c0` of
  2026-11-20 with later fixes).
- `0005`, my own: a wait for the GPU that lasts longer than 1.5 ms sleeps for a sixteenth of the time it has waited
  (50 µs to 1 ms) between looks, where it slept a millisecond: a wait of 3 ms ends about 0.1 ms after the GPU, not
  up to 1 ms. A fence's status is asked for without reading the clock.
- `0021`, `0022`: PS5_Mesa main's two newest commits, `0a89f373` (GC 10.1.3 NGG and
  compute-GS faults, pipelines whose shader upload failed refused) and `25771336`
  (direct GS scratch in the VRAM `gs_compute_heap`, passthrough GS detection), by
  Mihawk, ported onto the newer Mesa interfaces of the series. Their GC 10.1.3 bug
  traits go through the series' `RADV_PS5_GFX101_WORKAROUNDS` switch.
- `0023`: Mesa main `116fd763a9c3` (2026-12-20, freedesktop.org) merged into that tree,
  as one patch (the merge's diff against its first parent). The commit message lists
  every conflict and its resolution; judgement calls are marked
  `/* PS5 merge 2026-12-21 */` in the source.
- `0024`: Mesa main `a9441627c9a2` (2026-12-21) merged in the same way: two rusticl
  commits, one of which lists `FPFastMathModeINTEL` in `spirv_to_nir.c` (compiled into
  RADV). No conflicts.
- `0025`: Mesa main `00db82fb0ac5` (2026-12-21) merged in the same way, as the newest
  nightly before M6. No conflicts.
- `0026`: Mesa main `9232a22c366f` (2026-12-21) merged in the same way, as the newest
  nightly before M7: two `spirv_to_nir` structured control-flow fixes (compiled into
  RADV: a break to a selection merge that skips an early merge keeps its wrapper loop;
  a continue inside nested switch cases breaks out of every wrapper loop between it and
  its loop) and etnaviv changes (not built). No conflicts.
- `0027`: a database that one process alone uses (the PS5's) is read without waiting: the
  lock covers the lookup in memory, the file is read beside other reads and writes, and
  the access times go to the index file in one write, at a compaction or the close.
- `0028`: Mesa main `874418e5f766` (2026-12-23) merged in the same way: nir and util fixes,
  and ACO and RADV work for GFX12 and GFX13. No conflicts.
- `0029`: such a database gathers its writes in memory, where lookups find them, and a thread
  writes them in large pieces, the entries before the index that names them; a close takes at
  most five seconds. `mesa_cache_db_set_writer` lets the title do the writing through its write
  helper (`ps5/broker`).
- `0030`: Mesa main `6ba18dfde6c2` (2026-12-23) merged in the same way: licence texts in the Mac
  OpenGL code, which is not built.
- `0031`: submissions are handed to AGC by a thread of their own (Mesa's `util_queue`), in order:
  the call held Cemu's GPU thread for up to 31 % of its time. `RADV_PS5_SUBMIT_THREAD=0` is the way
  it was.
- `0032`: Mesa main `80b500ce9667` (2026-12-25) merged in the same way: RADV reads more environment
  options safely, a missing terminator in `radv_queue_disable_options`, small nir work. One
  conflict, in how the VRS config file is read.
- `0033`, my own: with `RADV_PS5_STRAY_READS=1` (the title sets it) the free addresses of the device-memory region
  are the zero block of sparse resources, so a shader's read there does not end the title. Test: `ps5/tests/driver`.
- `0034`, my own: no address without memory while buffers come and go (`0033` unmapped the zero block before it mapped a
  buffer there, and a read in between still ended the title); the region's first 6 GiB; buffers of 32 MiB and more are
  reported with their addresses.
- `0035`, my own: the title's boot log has the places of buffers of 32 MiB and more, the block's mappings that failed, and
  with `RADV_PS5_SHADER_PLACES=1` each shader's stage, addresses and hash (the console names a GPU fault by addresses alone).
- `0036`, my own: a render pass's dependency on itself is no wait at its begin; with `RADV_PS5_DRAW_ON=1` a pass that
  only draws on where earlier ones drew does not wait for the GPU or empty its caches.
- `0037`, my own: a draw waits, in the command processor's prefetch parser too, for the indices and counts that its geometry shader's
  compute passes wrote. `ps5/tests/driver/run-index-wait-test.sh` reads it from the command stream.
- `0038`, my own: the threaded recording's worker also ends the command buffers and makes the submits, so a submit costs the
  thread that draws a quarter of what it did. `ps5/tests/guest/driver-recording.py check` finds the same command streams.
- `0039`, my own: with two threads at the queue, the number of the last finished submission could jump far ahead, and no wait for the GPU
  waited any more. `ps5/tests/driver/run-queue-poll-test.sh` runs the driver's function beside a submitting thread.
- `0040`, my own: a pipeline whose geometry shader runs as compute is in the driver's shader cache like any other. `run-index-wait-test.sh` makes one,
  takes it from the cache in a new process where compiling is forbidden, and compares the command streams. The compiled code is the same, so the cache key stays.

Each folder's `EXPECTED_TREE` is the tree the series gives. Everything compares trees, never
commit ids: the series give the same trees on every machine. `ps5/tools/build-radv.sh`
applies both series to their bases in throwaway worktrees, checks the trees, checks that
`deps.lock`'s commits have them where a checkout holds them, and (`release`) builds the
release archive with PS5_Vulkan's own `tools/build-radv.sh` in a worktree of PS5_Vulkan at
the series' commit, from PS5_Mesa at the series' commit, with the build id in
`SHADER_BUILD_ID` (the same shader cache key wherever it is built), into `.deps/radv-release`.
`link-title.sh` takes any PS5_Vulkan checkout at the series' tree.

`SHADER_BUILD_ID` is RADV's shader cache key. A new one makes a player's games compile all their pipelines again, so
it changes only with a driver that may compile shaders differently: it is the two trees (PS5_Mesa's, then PS5_Vulkan's)
of the first such driver. `SHADER_SOURCES` is the checksum of all sources but those for how the driver submits and
waits; `build-radv.sh` refuses the old key when they are others.

```sh
git clone https://github.com/mihawk-99/PS5_Mesa && cd PS5_Mesa
git checkout "$(cat ../Cemu-PS5/ps5/patches/PS5_Mesa/BASE)"
git am ../Cemu-PS5/ps5/patches/PS5_Mesa/*.patch
test "$(git rev-parse HEAD^{tree})" = "$(cat ../Cemu-PS5/ps5/patches/PS5_Mesa/EXPECTED_TREE)"
```

Status: the release archive is built from a fresh checkout of the three public repositories
(the debug one last at `f2093550c272`), never run on the console. The first console
run of this driver starts with an empty shader cache.

Mesa's licences apply to the Mesa patches (its PS5 winsys is MIT). HDR10 framebuffers on
request (`0014`) is OGBox's (Press5elect), after VLC for PS5's `patches/mesa/0001-videoout-hdr10.patch` (ZiZc3,
GPL-3.0), so the driver as built is GPL-3.0; the title's notices say so and carry the text.
`0021` and `0022` are Mihawk's. The PS5_Vulkan patches are GPL-3.0-or-later.
Crux2's, OGBox's and Cemu-PS5's own changes: by Press5elect.
