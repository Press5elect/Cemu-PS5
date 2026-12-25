# 05 — PPC (Espresso) recompiler and CPU core: PS5 feasibility

Scope: Cemu's CPU core only (interpreter, recompiler, guest memory, code cache, fibers/scheduler, FP state, timers) against the PS5 homebrew target (Zen 2, `x86_64-sie-ps5` clang 18, SysV AMD64, FreeBSD-like kernel, static link, the PS5_PayloadSDK fork's platform layer).

Sources: Cemu upstream `/home/user/cemu-research/Cemu` at `2a7f632d` (2026-12-17). `git ls-remote origin HEAD` on 2026-12-20 returned the same commit, so this is the newest upstream. Also read: the owner's Crux2, PSFlycast, PSSwanStation, PS5_RexGlue, LCS and the ps5-porting/ps5-homebrew skill references.

Labels:
- **VERIFIED**: read in the code, or tested here.
- **INFERRED**: reasoned from verified facts, not tested.
- **UNKNOWN**: only a console run can settle it.

---

## 1. Verdict

**Feasible. The recompiler is not usable unmodified, but the changes are small, contained and well understood.** Nothing in the IML front end, the optimiser, the register allocator or the interpreter has to be rewritten. The x86-64 backend needs one real change (calling convention), plus platform shims around it.

There are four blockers. Each is in a known place.

1. **The backend's calling convention does not compile for the PS5 target.** (VERIFIED, tested)
   - The x64 backend is Microsoft-x64-ABI internally. Upstream bridges to SysV on Linux, macOS and BSD with `__attribute__((ms_abi))` (`ATTR_MS_ABI`, `src/Common/precompiled.h:582-586`).
   - `clang 18 -target x86_64-sie-ps5` rejects it: `'ms_abi' calling convention is not supported for this target`. The same file compiles with `-target x86_64-unknown-freebsd`.
   - The surface is small. Five C++ functions and one generated trampoline: `PPCRecompiler_virtualHLE`, `fres_espresso`, `frsqrte_espresso`, `PPCRecompiler_GetTBL`/`GetTBU`, and `PPCRecompiler_enterRecompilerCode`.
2. **Executable memory.** (VERIFIED)
   - The code cache comes from `MemMapper::AllocateMemory(nullptr, 4 MiB, P_RWX)` → `mmap(PROT_READ|WRITE|EXEC)` (`BackendX64.cpp:1345-1364`, `MemMapperUnix.cpp`).
   - On the console `mmap(PROT_EXEC)` is refused. Use `ps5platform/exec.h` instead.
3. **Guest memory and the jump table come from plain `mmap`, which draws on the small flexible budget.** (VERIFIED code; budget per the owner's docs)
   - Guest memory: a 4 GiB reservation with about 1.3–1.5 GiB committed.
   - Jump table: a 512 MiB reservation, committed in 8 MiB pieces.
   - Both must move to direct memory through `ps5platform/shm.h` / `ps5_vrange_reserve`, placed outside the GPU window.
4. **Fibers.** (VERIFIED, from owner evidence)
   - `util/Fiber/FiberUnix.cpp` keeps each fiber's context in `malloc(sizeof(ucontext_t))` and uses `getcontext`/`makecontext`/`swapcontext`.
   - On the console, `getcontext`/`swapcontext` write past the SDK's `ucontext_t`. PS5_RexGlue caught a heap overrun on exactly this pattern (`PS5_RexGlue/include/rex/thread/fiber.h:61-71`; Condemned 2, CE-108255-1).

There is also one **accuracy item** that will not crash but will diverge from upstream: the floating-point state.
- PS5 titles start with MXCSR `0x9fe0` (FTZ **and DAZ** on).
- Cemu's core threads only OR in FTZ: `_mm_setcsr(_mm_getcsr() | 0x8000)` in `coreinit_Thread.cpp:27-31`. That leaves DAZ on.
- Cemu on PC runs FTZ=1, DAZ=0, so this must be set explicitly.

What already fits PS5 well (VERIFIED):
- No fastmem fault handling. Every guest access is `R13(memory_base) + 32-bit EA`. No signal handler is involved in normal execution.
- No rel32 reach constraints. Every call or jump out of generated code is `mov rax, imm64; call/jmp rax`, or an indirect `jmp [R15 + disp32]` through the jump table.
- Generated code is never patched after it is published, so it is W^X-friendly. RWX from `exec.h` is enough, with no dual mapping.
- `cpuid`-based feature detection works on the console (Crux2 uses cpuinfo there).
- Zen 2 has every optional feature the backend uses: MOVBE, LZCNT, BMI2, AVX. The backend uses no AVX-512.
- The `fastPext` rule already turns PEXT off on Zen 2.
- 16 KiB host pages already work upstream: Apple Silicon support, commit `00ff5549`.
- BSD is an upstream build target since `4efa40c5` (2025-07-22), and `__FreeBSD__=9` is predefined for `x86_64-sie-ps5` (tested).

Estimated size of the modification: about 300–500 lines, in roughly 8 files, plus new `MemMapperPS5.cpp` and `FiberPS5` files. That estimate is INFERRED; it is not a measurement.

---

## 2. Component table

| Component | Works as-is on PS5? | Evidence | Required modification (file/function) |
|---|---|---|---|
| Interpreter (`Interpreter/PPCInterpreterImpl.cpp`, templated `PPCInterpreterContainer<>`; `PPCInterpreterSlim_executeInstruction` for HLE usermode, `PPCInterpreterFull_*` for LLE) | **Yes** (compiles as portable C++) — INFERRED | Pure C++; memory via `memory_base + addr` + `_swapEndianU32` (BSD branch `bswap32`, `precompiled.h:177-210`). Used alongside JIT: `PPCScheduler.cpp:78-88` and `coreinit` callbacks run interpreter until recompiled code is available or when a function failed to recompile (unsupported opcode → whole function rejected, `PPCRecompilerImlGen.cpp:1908+`). | None functional. FP state, see row "MXCSR". |
| Interpreter FPU / paired singles (`PPCInterpreterFPU.cpp`, `PPCInterpreterPS.cpp`) | **Mostly** — accuracy depends on MXCSR | Uses host SSE double/float math with software helpers (`flushDenormalToZero`, `roundTo25BitAccuracy`, `ConvertToDoubleNoFTZ`). FPSCR rounding modes not emulated (`PPCInterpreterFPU.cpp:279` "todo"); assumes host round-to-nearest. PS5 default RC = nearest ✔ but DAZ=1 ✘. | Set DAZ off (see MXCSR row). Build with `-fdenormal-fp-math=ieee` (already mandatory in the owner's toolchain). |
| MXCSR / host FP state | **No** (silent divergence) — VERIFIED code; PS5 default per `platform-contracts.md` | `ConfigureHostFloatingPointEnvironment()` (`coreinit_Thread.cpp:27`) only ORs `0x8000`; called in `OSSchedulerCoreEmulationThread` (`:1361`) and `__OSFiberThreadEntry` (`:1314`). PS5 starts `0x9fe0` ⇒ result keeps DAZ. Recompiler's `_x64XMM_mxCsr_ftzOn/Off` constants (`PPCRecompiler.cpp:657`) are never used by emitted code. `PPCRecompiler_enter` resets rounding bits only on Windows (`PPCRecompiler.cpp:120-125`). | Under `__PROSPERO__`: `_mm_setcsr((_mm_getcsr() & ~0x0040u) | 0x8000u)` (i.e. 0x9F80 + RC preserved). Call `ps5_fp_ieee()` at CRT start and propagate MXCSR through a `pthread_create` wrap for all other threads (PSFlycast `shell/ps5/runtime/ps5_crt.cpp:93`, `shell/ps5/ps5_threads.cpp:49-86`). |
| Function boundary tracker (`PPCFunctionBoundaryTracker.h`) | **Yes** — INFERRED | Pure C++ over guest memory; reads were hardened against unmapped memory in `d1ca2e98` (2026-10). | None. |
| PPC→IML gen, IML passes, register allocator (`PPCRecompilerImlGen*.cpp`, `IML/*`) | **Yes** — VERIFIED code | Portable C++. Host specifics limited to: physical register pools (`PPCRecompiler.cpp:274-306`), x86 call convention for `CALL_IMM` (`IMLRegisterAllocator.cpp:176-192`: params RCX/RDX/R8, volatile RAX,RCX,RDX,R8-R11,XMM0-5 = MS x64), BMI2-dependent shift constraint (`:161`). | None if the thunk approach (below) is used; the allocator's MS-x64 model stays valid inside generated code. |
| x64 emitter | **Yes** | Cemu's own generated emitter (`BackendX64/x86Emitter.h` "auto generated", + `BackendX64Gen*.cpp`); no asmjit/xbyak (xbyak_aarch64 only for AArch64, `src/Cafe/CMakeLists.txt:625`). | None. |
| Host CPU feature detection (`Common/cpu_features.cpp`) | **Yes** — VERIFIED (owner) | Direct `cpuid` via `<cpuid.h>`. Owner's Crux2 runs cpuinfo (cpuid) on PS5; note APIC ids read 0 (`Crux2/ps5/patches/pcsx2/ps5.patch:28295`). Features used: MOVBE (loads/stores), LZCNT (cntlzw), BMI2 (SHLX/SHRX/SARX, PEXT if `fastPext`), AVX (VEX FPU ops), `invariant_tsc`. `fastPext` = BMI2 && (Intel || AMD family ≥ 0x19) ⇒ off on Zen 2 (fam 0x17), correct. AVX check lacks XGETBV/OSXSAVE test (irrelevant on PS5). | None. Optionally hard-wire features under `__PROSPERO__` (fixed hardware) to skip detection. |
| x64 backend ABI (enter/leave, HLE call, `CALL_IMM`) | **No — does not compile** — VERIFIED (tested) | `ATTR_MS_ABI` = `__attribute__((ms_abi))` on GNUC (`precompiled.h:582`). Used on: `PPCRecompiler_enterRecompilerCode`/`leave*` pointers (`PPCRecompiler.cpp:56-58`, `.h:126,165-167`), `PPCRecompiler_virtualHLE` (`BackendX64.cpp:156`), `fres_espresso`/`frsqrte_espresso` (`PPCInterpreterInternal.h:194-195`), `PPCRecompiler_GetTBL/TBU` (`PPCRecompilerImlGen.cpp:449-454`). Enter trampoline reads args in RCX/RDX and saves RBX,RBP,RDI,RSI,R12-R15,XMM6-15 (`BackendX64.cpp:1609-1657`). HLE call passes RCX/RDX with shadow space (`:276-290`). `clang -target x86_64-sie-ps5` rejects `ms_abi` ("not supported for this target"); `-target x86_64-unknown-freebsd` accepts it; `naked` and `sysv_abi` accepted on sie-ps5 (tested, clang 18.1.3). Linux/macOS/BSD x86-64 currently work only because of this attribute (no separate SysV path exists). | **Recommended (minimal, keeps IML untouched):** (a) `#define ATTR_MS_ABI` empty when `__PROSPERO__`; (b) in `PPCRecompilerX64Gen_generateEnterRecompilerCode` add `mov rcx,rdi; mov rdx,rsi` at entry under `__PROSPERO__` (it already saves a superset of SysV callee-saved regs); (c) at init emit one MS→SysV adapter thunk per C++ target (5 targets) into exec memory: save RSI, RDI, XMM6-15, realign RSP to 16, `mov rdi,rcx; mov rsi,rdx; mov rdx,r8`, call, restore, ret; (d) `PPCRecompilerX64Gen_imlInstruction_macro` (MACRO_HLE) and `_call_imm` call the thunk instead of the raw function (map in `make_call_imm` sites or in the emitter). Alternative: retarget the backend to SysV natively (edit `IMLRegisterAllocator.cpp:176-192` and the emitter call sites) — more invasive and all XMM become volatile around calls (more spills). Fallback: compile the 3 affected TUs with `-target x86_64-unknown-freebsd` (not recommended; deviates from the owner's mandatory wrapper). |
| Red zone / stack | **Yes** — INFERRED | Inside JIT code **RSP = PPCInterpreter_t*** (`REG_RESV_HCPU = X86_REG_RSP`, `BackendX64.h:47`); calls push into 128 KiB `padding` in front of `ppcInstance` (`coreinit_Thread.cpp:87-89`) or 0x6000 prefix (`PPCInterpreterMain.cpp:19`). HLE calls switch to the real host stack saved in `hCPU->rspTemp`. A SysV callee's 128-byte red zone lands in the padding. | Thunks must realign RSP (`and rsp,-16`) before calling SysV code. A signal delivered while in JIT code lands in the padding — crash handler should use `SA_ONSTACK` (Crux2 does: `PS5HostSys.cpp` `PageFaultHandler::Install`). |
| Code cache allocation | **No** — VERIFIED | `PPCRecompilerX86_allocateExecutableMemory` (`BackendX64.cpp:1345-1364`): bump allocator, new 4 MiB `mmap(RWX)` chunk at any address when full; never freed (`PPCRecompiler_deleteFunction` "todo - free x86 code", `PPCRecompiler.cpp:592`). No size cap. | Under `__PROSPERO__` take chunks from `ps5_exec_allocate(size, hint)` (PSSwanStation `src/common/jit_code_buffer.cpp:46-51`) or `ps5_exec_alloc` (Crux2 `ps5/common/PS5HostSys.cpp:242-262`). Use larger chunks (e.g. 32–64 MiB) to keep region count low; placement is free (no rel32 to host code). Log cumulative size in the boot log. Optional: code GC on invalidation (upstream lacks it). |
| W^X / dual mapping | **Not needed** — VERIFIED (owner) | `exec.h` regions are RWX by default; protection change ~26 µs (skill `memory-and-jit.md`). Cemu writes code once with `memcpy` (`BackendX64.cpp:1600`) before publishing it in the jump table under the spinlock; code is not patched afterwards; cross-function links go through the data jump table. | None. If a future platform rule forced RW/RX aliases: return both pointers from `allocateExecutableMemory`, `memcpy` to the RW alias, store the RX address in `x86Code` and jump table; relocs are intra-function relative so no other change (~4 call sites). |
| rel32 reachability | **Yes (no constraint)** — VERIFIED | All external targets via `mov reg, imm64` (`BackendX64.cpp:288, 293-295, 537, 1630-1632, 1671`); table/constant access via `[R15 + disp32]` with `PPCRecompilerInstanceData_t` (jump table 512 MiB + XMM constants, `PPCRecompiler.h:128-151`); `MACRO_BL/B_FAR` fall back to scaled-index form if `offset ≥ 2 GiB` (`BackendX64.cpp:205-243`). | None. Crux2's `ReserveNear`/`NEAR_REACH` is unnecessary for Cemu. |
| Jump table (`ppcRecompilerDirectJumpTable`) | **No** (memory source) — VERIFIED | `PPCRecompilerInstanceData_t` reserved with `MemMapper::ReserveMemory(nullptr, ~512 MiB)` (`PPCRecompiler.cpp:687`); 8 MiB committed per 4 MiB guest block on demand (`PPCRecompiler_reserveLookupTableBlock`, `:513-528`) and every entry written immediately (so the whole 8 MiB becomes resident). Guest code area 0–0x10000000 ⇒ max 64 blocks = 512 MiB; typical commit = blocks covering RPL text + trampoline + codecave. Lookup is lock-free (`JMP [R15+RDX*2+off]`), writers under `FSpinlock`. | Back it with direct memory: reserve via `ps5_vrange_reserve`, commit 8 MiB pieces as `ps5_shm` objects mapped `PS5_SHM_FIXED` (Crux2/PSFlycast pattern). Implement inside a new `util/MemMapper/MemMapperPS5.cpp` so `PPCRecompiler.cpp` stays unchanged. |
| Guest memory (`MMU.cpp`) | **No** (memory source); model itself fits — VERIFIED | `memory_init`: one 4 GiB `ReserveMemory(nullptr)` (`MMU.cpp:132-133`), ranges committed by `mprotect` from the reservation (`MMURange::mapMem`, `:89-104`; `MemMapperUnix.cpp AllocateMemory`). No mirrors/aliases (`OSMapMemory` ignores the physical address, `coreinit_MemoryMapping.cpp:116-138`); base is any address (loaded as imm64 into R13). Largest ranges: MEM2 1 GiB, TEXT 224 MiB, OVERLAY 448 MiB (optional), FG bucket 64 MiB, MEM1 32 MiB. | `MemMapperPS5.cpp`: `ReserveMemory` → `ps5_vrange_reserve` placed outside the GPU window `0x2_0000_0000–0x3_0000_0000` (Crux2 `PS5HostSys.cpp:42-44`); `AllocateMemory(fromReservation)` → direct-memory commit mapped at the address (64 KiB direct units per PSFlycast `posix_vmem.cpp:42`; round small ranges such as `0xFFFFF000/0x1000` and `0xFFC00000/0x5000` out to the unit); `FreeMemory` → `ps5_shm_unmap(..., PS5_SHM_KEEP_RESERVED)`; `GetPageSize` → 16384. |
| Fastmem / SIGSEGV | **Not used** — VERIFIED | No fault-driven paths: JIT accesses are `[R13 + reg + imm]` (`BackendX64.cpp:333-500`); MMIO (`0x0C/0x0D000000`) only from LLE/explicit handlers (`MMU.cpp:418-500`). `ExceptionHandler_posix.cpp` is crash-reporting only (`sigaction` for SEGV/BUS/ILL/… → backtrace via `execinfo`); register read uses Linux `gregs[REG_RIP]` only under `BOOST_OS_LINUX` (`:97-99`). | Replace with owner's crash/boot-log handler using `ps5platform/context.h` (`uc_mcontext.mc_rip`), chain-to-previous, `SA_ONSTACK`. Drop `execinfo` dependency (`src/CMakeLists.txt:245-247` links it on BSD) unless the SDK provides it (UNKNOWN). Optionally resolve faulting RIP inside JIT via `PPCRecompiler_findFuncRanges` (`PPCRecompiler.cpp:544`). |
| Code invalidation / SMC | **Yes** — VERIFIED | `PPCRecompiler_invalidateRange` (`PPCRecompiler.cpp:596-616`): under spinlock, unlink jump-table entries of intersecting functions, queue range so in-flight compiles are discarded (`makeRecompiledFunctionActive`, `:367-428`). Callers: RPL load/unload (`rpl.cpp:32,1678,1682`), graphic-pack patches (`GraphicPack2PatchesApply.cpp:409,422`), `OSCodegen` writes (`coreinit_CodeGen.cpp:112`), debugger/GDB breakpoints. No write-protection-based SMC detection. Threads still inside an invalidated function keep running old code safely because code is never freed. | None. Consequence: code cache grows monotonically ⇒ size cap/overflow policy needed on PS5 (allocate further exec regions). |
| Recompiler worker thread | **Yes** — INFERRED | One async thread (`PPCRecompiler_thread`, `:457-498`) polling the queue every 10 ms; interpreter runs meanwhile. | Pin to a non-emulation core with the owner's thread layout. |
| Multi-core modes | **Yes** — VERIFIED code | `CPUMode`: SinglecoreInterpreter / SinglecoreRecompiler / MulticoreRecompiler (dual-core deprecated → multicore) (`CemuConfig.h:148-155`, `ActiveSettings.cpp:69-79`). `OSSchedulerBegin(1 or 3)` creates 1 or 3 `std::thread`s (`coreinit_Thread.cpp:1395-1411`). No host affinity/priority set anywhere for these threads. | Apply Crux2/PSFlycast thread layout (`cpuset_setaffinity`, `Crux2/ps5/frontend/ps5_thread_layout.cpp:32-68`): 3 Espresso threads on 3 distinct physical cores (title sees logical CPUs 0–12, 2n/2n+1 = SMT pair per Crux2 patch note), GPU thread on a 4th. |
| Fibers (`util/Fiber/FiberUnix.cpp`) | **No** — VERIFIED (owner evidence) | `malloc(sizeof(ucontext_t))` + `getcontext/makecontext/swapcontext`; 2 MiB `malloc` stacks. On PS5 the console's `getcontext` writes more than the SDK's `ucontext_t` (RexGlue reserves 16 KiB, `fiber.h:61-71`, and logs the written size at first use, `fiber_posix.cpp:36-58`). On FreeBSD `swapcontext` is a system call (INFERRED cost per guest thread switch). | Minimum: allocate a 16 KiB context room (RexGlue pattern). Recommended: `FiberPS5.cpp` with a small asm context switch (save RBX,RBP,R12-R15,RSP, MXCSR, x87 CW; no syscall). Keep the `Fiber` interface unchanged. |
| TLS in CPU paths | **Yes**, slower — INFERRED | `thread_local` in `PPCInterpreterMain.cpp:6` (current hCPU, accessed by every HLE call via `PPCRecompiler_virtualHLE`), `coreinit_Thread.cpp:74-75`, `coreinit_Scheduler.cpp:4`, `FiberUnix.cpp:5`. PS5 uses `-femulated-tls` ⇒ each access is a call (`memory-and-jit.md`). `TLS_WORKAROUND_NOINLINE` already guards fiber migration. | None required. Possible later optimisation: pass hCPU explicitly in HLE paths. |
| Timers | **Partly** — VERIFIED code; PS5 costs per owner | `PPCTimer` uses `__rdtsc` with a ~3 s calibration thread at boot (`PPCTimer.cpp:34-82`, waited by `CafeSystem.cpp:979`). `HighResolutionTimer::now` on BSD = `clock_gettime(CLOCK_MONOTONIC)` (`HighResolutionTimer.cpp:16-20`), ~20 µs syscall on PS5 (Crux2 `ps5/frontend/ps5_clock.h:6-10`). | Under `__PROSPERO__`: `_rdtscFrequency = sceKernelGetTscFrequency()` (removes 3 s boot wait); reuse Crux2's `ps5_clock.c` `clock_gettime` wrap for the whole title. |
| Spinlocks / sync | **Yes** — INFERRED | `FSpinlock` (`_mm_pause`), std::mutex/condition_variable (`util/helpers/Semaphore.h:108-113`), `SlimRWLock` on unix platform header. | None. |
| Build/predefs | **Mostly** — VERIFIED (tested) | `x86_64-sie-ps5` predefines `__x86_64__`, `__FreeBSD__ 9`, `__PROSPERO__`, `__SCE__`, `__AVX2__`, `__BMI2__`, `__MOVBE__`, `__LZCNT__`, `__FMA__` ⇒ `ARCH_X86_64` and Boost.Predef `BOOST_OS_BSD` paths are taken. GDB stub uses Linux `prctl` only under `BOOST_OS_LINUX`. | Disable GDB stub on PS5. Rest is handled by the overall port's build (other report). |

---

## 3. Details by topic

### 3.1 Interpreter (VERIFIED unless marked)
- Dispatch: `PPCInterpreterContainer<T>::executeInstruction` (`PPCInterpreterImpl.cpp:440`). There are two instantiations: `PPCItpCafeOSUsermode` (HLE, "Slim", `:1255`) and `PPCItpSupervisorWithMMU` (LLE, `:1262`).
- Use alongside the JIT, in `PPCCore_executeCallbackInternal` (`PPCScheduler.cpp:60-103`) and the coreinit scheduler: each quantum (`ppcThreadQuantum = 45000`, overridable per game) first tries `PPCRecompiler_attemptEnter`. Whatever cycles remain run in the interpreter. Unvisited addresses are queued for asynchronous recompilation.
- A function that contains an opcode the IML generator cannot handle is rejected as a whole and stays interpreted (`unsupportedInstructionFound`, `PPCRecompilerImlGen.cpp:1910+`).
- HLE: guest opcode 1 → `MACRO_HLE` → `PPCRecompiler_virtualHLE` → `PPCInterpreter_getHLECall(id)(hCPU)` (`BackendX64.cpp:156-173`). This runs on the fiber's real stack (`rspTemp`).
- Big-endian access: `memory_base + EA`, then `_swapEndian*`. Float loads use the integer-exact `ConvertToDoubleNoFTZ`/`ConvertToSingleNoFTZ` (`PPCInterpreterHelper.h:138-189`), which do not depend on MXCSR.
- Arithmetic uses host SSE (`double`/`float`) and is MXCSR-dependent for denormals. With DAZ=1, denormal inputs become zero, which differs from Cemu on PC (FTZ only). INFERRED impact: rare numerical differences. They are hard to debug, so fix it rather than ignore it.

### 3.2 Recompiler pipeline (VERIFIED)
`PPCRecompiler_visitAddressNoBlock` marks the entry as visited and queues it. The worker thread then runs:
1. `PPCFunctionBoundaryTracker::trackStartPoint`
2. `PPCRecompiler_generateIntermediateCode` (PPC→IML, `PPCRecompilerImlGen*.cpp`)
3. `PPCRecompiler_ApplyIMLPasses`:
   - `isolateEnterableSegments`
   - float/int copy optimisations
   - standard pass
   - single-precision store optimisation
   - `IMLRegisterAllocator_AllocateRegisters` (range-based allocator; GPR pool of 12 regs, XMM0-14 with XMM15 as temp)
4. `PPCRecompiler_generateX64Code`
5. `makeRecompiledFunctionActive` (jump-table publish under spinlock)

Reserved host registers:
- R13 = memory_base
- R14 = temp
- R15 = instance data / jump table
- RSP = hCPU

Compile-time switches are only `PPCREC_FORCE_SYNCHRONOUS_COMPILATION` and `PPCREC_LOG_RECOMPILATION_RESULTS` (`PPCRecompiler.cpp:23-24`). Runtime switches are `--force-interpreter`, `--force-multicore-interpreter`, the PPCRec address window (`LaunchSettings`), and dumping recompiled functions to `dump/recompiler/`.

Turn the dump off on PS5. It writes to internal storage, against the owner's NVMe-wear rule.

### 3.3 ABI (VERIFIED, tested)
- There is no `_WIN32` vs unix split in the backend. One MS-x64 convention is used everywhere, and `ATTR_MS_ABI` makes clang/gcc on SysV hosts call into and out of it correctly.
- On PS5 the attribute is rejected (`PSOSTargetInfo` accepts only the C convention; reproduced with clang 18.1.3: `-target x86_64-sie-ps5` errors, `-target x86_64-unknown-freebsd` compiles).
- Fix: the thunk approach in the table. It touches only `precompiled.h` (the macro), `BackendX64.cpp` (enter trampoline prologue, thunk generation, `MACRO_HLE` and `call_imm` targets) and possibly `PPCRecompilerImlGen*.cpp` if the thunk address is substituted at `make_call_imm` time.
- Upstream runs on Linux/macOS x86-64 and builds on BSD (`4efa40c5`). That proves the SysV-host bridging works. It does not prove a SysV-native backend exists.

### 3.4 Executable memory (VERIFIED)
- Upstream: 4 MiB RWX `mmap` chunks, a bump allocator, no freeing, no size limit, no W^X support anywhere in the tree (no `MAP_JIT`, `pthread_jit_write_protect` or icache flush calls).
- PS5 (owner's measured platform contract):
  - `exec.h` regions are direct memory, placed, RWX by default.
  - Asking for exec at map time is refused.
  - `sceKernelMprotect` costs about 26 µs.
  - The owner's later fix: hand out as many regions as asked. An early 128-region cap crashed a GameCube game.
  - Mapping: allocator → `ps5_exec_allocate`. No dual mapping. No reach constraint.
- The jump table and instance data are data, not code: use direct memory, not exec memory.

### 3.5 Invalidation (VERIFIED)
- Explicit range invalidation only. It is thread-safe through `recompilerSpinlock` plus the pending-invalidation list, which is checked before publishing.
- With 3 emulated cores, a core can still be inside old code. That is safe because the code is never freed.
- Recent fix to range tracking: `922f6179` (2026-11-18).

### 3.6 Guest memory (VERIFIED)
- 4 GiB virtual reservation at an OS-chosen base. Commit is per MMU range, and `OSMapMemory`/`OSUnmapMemory` work in 128 KiB guest pages (`Espresso::MEM_PAGE_SIZE = 0x20000`). That is compatible with 16 KiB host pages and 64 KiB direct-memory units.
- No host-fault-driven fastmem, no mirrors, no `shm` aliasing.
- The exception handler is crash-only.
- The `ucontext` register names on PS5 come from the fork's `sys/_ucontext.h`: `mc_rip`, with 48 bytes of offset compared with stock FreeBSD.

### 3.7 Threading (VERIFIED)
- One host thread per emulated core in multicore mode (3), or one in single-core mode.
- Guest threads are `ucontext` fibers multiplexed on those threads. Each core thread also has an idle fiber (`coreinit_Thread.cpp:1210-1245`) and a scheduler fiber (`:1378`).
- Waits use `std::condition_variable`. There are no high-resolution sleeps in the CPU path. The 10 ms `sleep_for` is in the recompiler worker and in TSC calibration.

### 3.8 Recent history (`git log --since=2024-01-01 -- src/Cafe/HW/Espresso`: 58 commits)
- **2025-04-26 `b089ae5b` "PowerPC recompiler rework (#641)"** (Exzap): new IML (`IMLInstruction`/`IMLSegment`), new register allocator (`IMLRegisterAllocator*`), new generated x86 emitter, backend split into `BackendX64/`.
- 2025-05-08 `de542410` FPU instruction rework. `557aff40` PSQ scaling.
- 2025-05-09 `081ebead` AArch64 backend. 2025-06-18 `00ff5549` Apple Silicon support (16 KiB pages).
- 2025-06-22 HLE table made thread-safe. 2025-06-28 more interpreter instructions.
- 2026-03..04: eflags optimisation fix, cleanups.
- 2026-09..11, a burst of correctness fixes (Crementif, Exzap):
  - `stfs` conversion (x64 and arm64)
  - `subfic` carry, division by zero and overflow, `sthbrx`, `mcrfs`/`fcmpo`
  - R12 memory-access fix (`fe6720c5`)
  - cold-code support
  - XMM6-15 save on entry (`8303fede`)
  - faster entry/exit, MXCSR intrinsic instead of `_controlfp`, about 32 ns → 6.5 ns per their benchmark (`540487bf`)
  - function scanning of unmapped memory (`d1ca2e98`)
  - invalidation range tracking (`922f6179`)
  - instruction fixes (`04eaa92a`, 2026-11-18)

Stability: actively maintained, with correctness fixes landing as recently as a month ago. Base the port on the newest upstream HEAD and rebase often. Do not freeze an older tag.

### 3.9 Performance-relevant facts
VERIFIED:
- MOVBE is used for byte-swapped loads/stores, LZCNT for `cntlzw`, BMI2 SHLX/SHRX/SARX for variable shifts (this also frees ECX for the allocator), and AVX VEX encodings in the FPU paths.
- PEXT is off on Zen 2.
- Cross-function linking is through the jump-table indirect `jmp`. There is no direct block patching.
- Entry/exit cost was optimised upstream (`540487bf`).
- The x64 backend uses no FMA: no FMA references in `BackendX64*`. PPC fused multiply-add is presumably split, which matters for accuracy, not for porting.

INFERRED:
- The MS→SysV thunks add a few instructions per HLE or `fres`/`frsqrte`/`mftb` call. This is unmeasured; HLE calls are already heavyweight.
- `-femulated-tls` adds a call per `thread_local` access in HLE paths.
- `swapcontext`-as-syscall would cost on every guest thread switch. The asm fiber removes it.

LTO/PGO can improve the interpreter, HLE (`coreinit` and the other libs), IML generation and the register allocator (compile latency). It cannot touch generated code. Crux2 already ships a PGO profile (`Crux2/ps5/pgo/crux2.profdata`), so the methodology exists.

### 3.10 Owner's other JIT infrastructure
- **Dynarmic (LCS):** no role. It is an ARM (A32/A64) guest → x86-64 recompiler (`press5elect/LCS/CMakeLists.txt:18-20`, `DYNARMIC_FRONTENDS "A32;A64"`). It has no PowerPC front end, and Cemu already has a complete PPC IML and x64 backend. (VERIFIED)
- **PS5_RexGlue:** Xbox 360 PowerPC → C++ *static* recompilation. It is not a JIT, it targets Xenon (64-bit PPC + VMX128), and it is per title. No code reuse for Cemu's dynamic recompiler. (VERIFIED from its README.) Its PS5 fiber fix *is* directly relevant (§2, Fibers).
- **Reusable infrastructure:**
  - `exec.h` and `shm.h` usage patterns (Crux2 `PS5HostSys.cpp`, PSSwanStation `jit_code_buffer.cpp`, PSFlycast `posix_vmem.cpp`)
  - MXCSR-inheriting `pthread_create` wrap (PSFlycast)
  - thread layout / affinity (Crux2, PSFlycast)
  - TSC clock (Crux2 `ps5_clock.c`)
  - crash and boot logging with `context.h`
  - PGO workflow (Crux2)
- The ps5-porting skill reports that Dolphin's PowerPC (Gekko) JIT runs on PS5 in PS5_RetroArch. That supports the general premise of a PPC→x86 JIT on this console, but it is not the same code. (Reported by the owner's docs; not checked here.)

---

## 4. Ordered modification list (initial CPU milestone)
1. `src/Common/precompiled.h`: `ATTR_MS_ABI` empty under `__PROSPERO__`.
2. `BackendX64/BackendX64.cpp`:
   - PS5 prologue in `PPCRecompilerX64Gen_generateEnterRecompilerCode`
   - new `PPCRecompilerX64Gen_generateAbiThunks()` called from `PPCRecompilerX64Gen_generateRecompilerInterfaceFunctions`
   - `MACRO_HLE` and `_imlInstruction_call_imm` call through the thunks
   - `PPCRecompilerX86_allocateExecutableMemory` → `ps5_exec_allocate` with a larger chunk size and boot-log accounting
3. New `src/util/MemMapper/MemMapperPS5.cpp` (direct-memory reserve/commit, GPU-window avoidance, 16 KiB page). Select it in CMake instead of `MemMapperUnix.cpp`.
4. New `src/util/Fiber/FiberPS5.cpp` (asm switch), or the minimal 16 KiB context room in `FiberUnix.cpp`.
5. `src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp` `ConfigureHostFloatingPointEnvironment`: FTZ on, DAZ off. Title-wide `ps5_fp_ieee()` plus the MXCSR-inheriting thread wrap.
6. `src/Cafe/HW/Espresso/PPCTimer.cpp`: `sceKernelGetTscFrequency` under `__PROSPERO__`. Title-wide `clock_gettime` wrap.
7. `src/Common/ExceptionHandler/`: PS5 crash and boot-log handler (owner infrastructure).
8. Host thread placement for the 3 core threads, the recompiler worker and the GPU thread.

Acceptance (CPU-only, before graphics):
- Boot a homebrew RPX or a simple title to its main loop in each CPU mode (interpreter, single-core recompiler, multicore recompiler).
- The boot log shows: exec bytes allocated, jump-table blocks committed, guest ranges committed, MXCSR per core thread, fiber context bytes written, TSC frequency.
- No `ExecuteNextHandler` crashes over a 30-minute soak.

---

## 5. Open questions only a console test can answer
1. **UNKNOWN:** Real code-cache growth for large titles over long sessions, given no freeing. It sets the exec-region budget and overflow policy. Measure the boot-log counter in three large open-world and racing titles (test codes in TESTING.md).
2. **UNKNOWN:** Whether `ps5_vrange_reserve` of 4 GiB (guest) plus about 512 MiB (jump table) plus exec regions all place cleanly alongside RADV's GPU window and the title image. Also whether commit and decommit at 16 KiB granularity inside a 64 KiB direct unit behaves (small MMU ranges, `OSUnmapMemory`).
3. **UNKNOWN:** Whether plain `mmap(PROT_NONE)` reservations count against flexible memory on PS5. It decides whether any upstream `ReserveMemory` path could stay; the recommendation replaces all of them regardless.
4. **UNKNOWN:** Exact bytes the console's `getcontext`/`swapcontext` write, and the cost per `swapcontext`. Decides minimal fix versus asm fiber; RexGlue's probe logs the former.
5. **UNKNOWN:** Whether `__rdtsc` in user mode on the title matches `sceKernelGetTscFrequency` and is invariant across cores. Crux2 measured 1,596,300,232 Hz agreeing with sleep; confirm under Cemu's three busy core threads.
6. **UNKNOWN:** Whether any kernel-delivered signal can arrive while RSP = hCPU inside JIT code (only crash signals are expected), and whether the console's signal frame fits the 128 KiB padding when not on an alternate stack.
7. **UNKNOWN:** Whether the SDK libc provides `execinfo` `backtrace()`. Irrelevant if replaced as recommended.
8. **UNKNOWN (accuracy):** Do any titles visibly change with DAZ on versus off? Run an A/B on a few physics-heavy titles to confirm that the DAZ-off fix matches PC Cemu output.
9. **UNKNOWN (performance):** Multicore-recompiler frame times with core threads pinned to distinct physical cores versus SMT siblings. Also the overhead of the MS→SysV thunks and emulated TLS on HLE-heavy scenes. Do not claim numbers until measured.
10. **UNKNOWN:** Whether clang's CSE of `llvm.threadlocal.address` across `Fiber::Switch` behaves the same with `-femulated-tls` as with native TLS: whether the existing `TLS_WORKAROUND_NOINLINE` guards suffice when fibers migrate between core threads. Test multicore mode with thread migration.
