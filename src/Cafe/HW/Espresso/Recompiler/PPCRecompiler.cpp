#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterInternal.h"
#include "PPCFunctionBoundaryTracker.h"
#include <numeric>
#include "PPCRecompiler.h"
#include "PPCRecompilerIml.h"
#include "util/containers/RangeStore.h"
#include "Cafe/OS/libs/coreinit/coreinit_CodeGen.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/OS/RPL/rpl_structs.h"
#include "config/ActiveSettings.h"
#include "config/LaunchSettings.h"
#include "Common/ExceptionHandler/ExceptionHandler.h"
#include "Common/cpu_features.h"
#include "util/helpers/fspinlock.h"
#include "util/helpers/helpers.h"
#include "util/MemMapper/MemMapper.h"

#include "IML/IML.h"
#include "IML/IMLRegisterAllocator.h"
#include "BackendX64/BackendX64.h"
#ifdef __aarch64__
#include "BackendAArch64/BackendAArch64.h"
#endif
#include "util/highresolutiontimer/HighResolutionTimer.h"
#if defined(__PROSPERO__)
#include "platform/ps5/diag/Profiler.h" // PS5: Debug > CPU Profiler names the game's functions
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "platform/ps5/diag/StuckCore.h"
#endif

#define PPCREC_FORCE_SYNCHRONOUS_COMPILATION	0 // if 1, then function recompilation will block and execute on the thread that called PPCRecompiler_visitAddressNoBlock
#define PPCREC_LOG_RECOMPILATION_RESULTS		0

struct ppcInvalidationRange
{
	MPTR startAddress;
	uint32 size;
	uint64 index; // invalidations are counted: one matters only to a function whose compile began before it

	ppcInvalidationRange(MPTR _startAddress, uint32 _size, uint64 _index) : startAddress(_startAddress), size(_size), index(_index) {};
};

// PS5: a game's first minutes queue thousands of functions, and until one is compiled the interpreter runs it.
// Each compile works on data of its own, so several threads take from the one queue.
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
constexpr size_t PPCREC_WORKER_COUNT = 3;
#else
constexpr size_t PPCREC_WORKER_COUNT = 1;
#endif
#if defined(__PROSPERO__)
void CemuPS5_RunBehindGame(bool behind); // platform/ps5/cpu/ThreadLayout.cpp
#endif
constexpr uint64 PPCREC_WORKER_IDLE = ~0ULL;

struct ppcRecompilerFuncRange
{
	MPTR	ppcStart;
	uint32  ppcSize;
	void*   x86Start;
	size_t  x86Size;
};

struct
{
	std::atomic_bool initialized{false};
	FSpinlock recompilerSpinlock;
	std::queue<MPTR> targetQueue;
	std::vector<ppcInvalidationRange> invalidationRanges; // only those a compile in progress may still have missed
	uint64 invalidationCount{0};
	std::array<uint64, PPCREC_WORKER_COUNT> workerBeganAt; // the invalidation count as the worker took its function, or PPCREC_WORKER_IDLE
	std::array<std::vector<PPCFunctionBoundaryTracker::PPCRange_t>, PPCREC_WORKER_COUNT> workerRanges; // the code the worker compiles
	std::array<std::vector<MPTR>, PPCREC_WORKER_COUNT> workerWaiting; // addresses in that code, queued again once it is compiled
	std::atomic_int_fast32_t recompilerEnableCount{0};
	// recompiler threads
	std::array<std::thread, PPCREC_WORKER_COUNT> workerThreads;
	std::atomic_bool workerThreadStopSignal{false};
	// what the queue cost since the last report, under recompilerSpinlock
	uint32 statFunctions{0};
	uint32 statLongestQueue{0};
	uint64 statCompileUs{0};
	uint64 statLongestUs{0};
	// PS5: functions the game has not reached yet, compiled while nothing it has reached waits (PPCRecompiler_ps5CompileAhead)
	std::vector<MPTR> ahead;
	size_t aheadNext{0};
	uint32 aheadCompiled{0};
	uint64 aheadUs{0};
	std::chrono::steady_clock::time_point aheadBegan;
	std::vector<uint32> checkEveryJump; // PS5: PPCRecompiler_ps5CheckEveryJump, under recompilerSpinlock
	// function storage
	RangeStore<PPCRecFunction_t*, uint32, 7703, 0x2000> functionStorage;
}s_ppcRecompilerState;

void ATTR_MS_ABI (*PPCRecompiler_enterRecompilerCode)(uint64 codeMem, uint64 ppcInterpreterInstance);
void ATTR_MS_ABI (*PPCRecompiler_leaveRecompilerCode_visited)();
void ATTR_MS_ABI (*PPCRecompiler_leaveRecompilerCode_unvisited)();

PPCRecompilerInstanceData_t* ppcRecompilerInstanceData;

#if PPCREC_FORCE_SYNCHRONOUS_COMPILATION
static std::mutex s_singleRecompilationMutex;
#endif

void PPCRecompiler_recompileAtAddress(uint32 address, uint64 beganAt, size_t worker = 0, bool onlyThis = false, uint32 mostBytes = 0xFFFFFFFF);

// this function does never block and can fail if the recompiler lock cannot be acquired immediately
void PPCRecompiler_visitAddressNoBlock(uint32 enterAddress)
{
	if (enterAddress >= PPC_REC_CODE_AREA_END || (enterAddress & 3) != 0)
		return;
#if PPCREC_FORCE_SYNCHRONOUS_COMPILATION
	if (ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] != PPCRecompiler_leaveRecompilerCode_unvisited)
		return;
	s_ppcRecompilerState.recompilerSpinlock.lock();
	if (ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] != PPCRecompiler_leaveRecompilerCode_unvisited)
	{
		s_ppcRecompilerState.recompilerSpinlock.unlock();
		return;
	}
	ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] = PPCRecompiler_leaveRecompilerCode_visited;
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	s_singleRecompilationMutex.lock();
	if (ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] == PPCRecompiler_leaveRecompilerCode_visited)
	{
		PPCRecompiler_recompileAtAddress(enterAddress, s_ppcRecompilerState.invalidationCount);
	}
	s_singleRecompilationMutex.unlock();
	return;
#endif
	// quick read-only check without lock
	if (ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] != PPCRecompiler_leaveRecompilerCode_unvisited)
		return;
	// try to acquire lock
	if (!s_ppcRecompilerState.recompilerSpinlock.try_lock())
		return;
	auto funcPtr = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4];
	if (funcPtr != PPCRecompiler_leaveRecompilerCode_unvisited)
	{
		// was visited since previous check
		s_ppcRecompilerState.recompilerSpinlock.unlock();
		return;
	}
	// add to recompilation queue and flag as visited
	s_ppcRecompilerState.targetQueue.emplace(enterAddress);
	s_ppcRecompilerState.statLongestQueue = std::max(s_ppcRecompilerState.statLongestQueue, (uint32)s_ppcRecompilerState.targetQueue.size());
	ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4] = PPCRecompiler_leaveRecompilerCode_visited;

	s_ppcRecompilerState.recompilerSpinlock.unlock();
}

void PPCRecompiler_recompileIfUnvisited(uint32 enterAddress)
{
	if (s_ppcRecompilerState.recompilerEnableCount <= 0)
		return;
	PPCRecompiler_visitAddressNoBlock(enterAddress);
}

void PPCRecompiler_enter(PPCInterpreter_t* hCPU, PPCREC_JUMP_ENTRY funcPtr)
{
#if BOOST_OS_WINDOWS
	uint32 prevCsr = _mm_getcsr();
	if (prevCsr & _MM_ROUND_MASK) [[unlikely]]
		_mm_setcsr(prevCsr & ~_MM_ROUND_MASK);
	PPCRecompiler_enterRecompilerCode((uint64)funcPtr, (uint64)hCPU);
	if (prevCsr & _MM_ROUND_MASK) [[unlikely]]
		_mm_setcsr((_mm_getcsr() & ~_MM_ROUND_MASK) | (prevCsr & _MM_ROUND_MASK));
	// debug recompiler exit - useful to find frequently executed functions which couldn't be recompiled
	#ifdef CEMU_DEBUG_ASSERT
	if (hCPU->remainingCycles > 0 && GetAsyncKeyState(VK_F4))
	{
		auto t = std::chrono::high_resolution_clock::now();
		auto dur = std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count();
		cemuLog_log(LogType::Force, "Recompiler exit: 0x{:08x} LR: 0x{:08x} Timestamp {}.{:04}", hCPU->instructionPointer, hCPU->spr.LR, dur / 1000LL, (dur % 1000LL));
	}
	#endif
#else
	PPCRecompiler_enterRecompilerCode((uint64)funcPtr, (uint64)hCPU);
#endif
	// after leaving recompiler prematurely attempt to recompile the code at the new location
	if (hCPU->remainingCycles > 0)
	{
		PPCRecompiler_visitAddressNoBlock(hCPU->instructionPointer);
	}
}

void PPCRecompiler_attemptEnterWithoutRecompile(PPCInterpreter_t* hCPU, uint32 enterAddress)
{
	cemu_assert_debug(hCPU->instructionPointer == enterAddress);
	if (enterAddress >= PPC_REC_CODE_AREA_END || (enterAddress & 3) != 0)
		return;
	if (s_ppcRecompilerState.recompilerEnableCount <= 0)
		return;
	auto funcPtr = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4];
	if (funcPtr != PPCRecompiler_leaveRecompilerCode_unvisited && funcPtr != PPCRecompiler_leaveRecompilerCode_visited)
	{
		cemu_assert_debug(ppcRecompilerInstanceData != nullptr);
		PPCRecompiler_enter(hCPU, funcPtr);
	}
}

void PPCRecompiler_attemptEnter(PPCInterpreter_t* hCPU, uint32 enterAddress)
{
	cemu_assert_debug(hCPU->instructionPointer == enterAddress);
	if (enterAddress >= PPC_REC_CODE_AREA_END || (enterAddress & 3) != 0)
		return;
	if (s_ppcRecompilerState.recompilerEnableCount <= 0)
		return;
	if (hCPU->remainingCycles <= 0)
		return;
	auto funcPtr = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4];
	if (funcPtr == PPCRecompiler_leaveRecompilerCode_unvisited)
	{
		PPCRecompiler_visitAddressNoBlock(enterAddress);
	}
	else if (funcPtr != PPCRecompiler_leaveRecompilerCode_visited)
	{
		// enter
		cemu_assert_debug(ppcRecompilerInstanceData != nullptr);
		PPCRecompiler_enter(hCPU, funcPtr);
	}
}
bool PPCRecompiler_ApplyIMLPasses(ppcImlGenContext_t& ppcImlGenContext);

PPCRecFunction_t* PPCRecompiler_recompileFunction(PPCFunctionBoundaryTracker::PPCRange_t range, std::set<uint32>& entryAddresses, std::vector<std::pair<MPTR, uint32>>& entryPointsOut, PPCFunctionBoundaryTracker& boundaryTracker)
{
	if (range.startAddress >= PPC_REC_CODE_AREA_END || range.length > PPC_REC_CODE_AREA_END - range.startAddress)
	{
		cemuLog_log(LogType::Force, "Attempting to recompile function outside of allowed code area");
		return nullptr;
	}
	uint32 codeGenRangeStart;
	uint32 codeGenRangeSize = 0;
	coreinit::OSGetCodegenVirtAddrRangeInternal(codeGenRangeStart, codeGenRangeSize);
	if (codeGenRangeSize != 0)
	{
		if (range.startAddress >= codeGenRangeStart && range.startAddress < (codeGenRangeStart + codeGenRangeSize))
		{
			if (coreinit::codeGenShouldAvoid())
			{
				return nullptr;
			}
		}
	}

	PPCRecFunction_t* ppcRecFunc = new PPCRecFunction_t();
	ppcRecFunc->ppcAddress = range.startAddress;
	ppcRecFunc->ppcSize = range.length;

#if PPCREC_LOG_RECOMPILATION_RESULTS
	BenchmarkTimer bt;
	bt.Start();
#endif

	// generate intermediate code
	IMLMemoryScope memoryScope;
	ppcImlGenContext_t ppcImlGenContext = { 0 };
	ppcImlGenContext.debug_entryPPCAddress = range.startAddress;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	s_ppcRecompilerState.recompilerSpinlock.lock();
	ppcImlGenContext.checkEveryJump = std::find(s_ppcRecompilerState.checkEveryJump.begin(), s_ppcRecompilerState.checkEveryJump.end(), range.startAddress) != s_ppcRecompilerState.checkEveryJump.end();
	s_ppcRecompilerState.recompilerSpinlock.unlock();
#endif
	bool compiledSuccessfully = PPCRecompiler_generateIntermediateCode(ppcImlGenContext, ppcRecFunc, entryAddresses, boundaryTracker);
	if (compiledSuccessfully == false)
	{
		delete ppcRecFunc;
		return nullptr;
	}

	uint32 ppcRecLowerAddr = LaunchSettings::GetPPCRecLowerAddr();
	uint32 ppcRecUpperAddr = LaunchSettings::GetPPCRecUpperAddr();

	if (ppcRecLowerAddr != 0 && ppcRecUpperAddr != 0)
	{
		if (ppcRecFunc->ppcAddress < ppcRecLowerAddr || ppcRecFunc->ppcAddress > ppcRecUpperAddr)
		{
			delete ppcRecFunc;
			return nullptr;
		}
	}

	// apply passes
	if (!PPCRecompiler_ApplyIMLPasses(ppcImlGenContext))
	{
		delete ppcRecFunc;
		return nullptr;
	}

#if defined(ARCH_X86_64)
	// emit x64 code
	bool x64GenerationSuccess = PPCRecompiler_generateX64Code(ppcRecFunc, &ppcImlGenContext);
	if (x64GenerationSuccess == false)
	{
		delete ppcRecFunc;
		return nullptr;
	}
#elif defined(__aarch64__)
	bool aarch64GenerationSuccess = PPCRecompiler_generateAArch64Code(ppcRecFunc, &ppcImlGenContext);
	if (aarch64GenerationSuccess == false)
	{
		delete ppcRecFunc;
		return nullptr;
	}
#endif
	if (ActiveSettings::DumpRecompilerFunctionsEnabled())
	{
		FileStream* fs = FileStream::createFile2(ActiveSettings::GetUserDataPath(fmt::format("dump/recompiler/ppc_{:08x}.bin", ppcRecFunc->ppcAddress)));
		if (fs)
		{
			fs->writeData(ppcRecFunc->x86Code, ppcRecFunc->x86Size);
			delete fs;
		}
	}

	// collect list of PPC-->x64 entry points
	entryPointsOut.clear();
	for(IMLSegment* imlSegment : ppcImlGenContext.segmentList2)
	{
		if (imlSegment->isEnterable == false)
			continue;

		uint32 ppcEnterOffset = imlSegment->enterPPCAddress;
		uint32 x64Offset = imlSegment->x64Offset;

		entryPointsOut.emplace_back(ppcEnterOffset, x64Offset);
	}

#if PPCREC_LOG_RECOMPILATION_RESULTS
	bt.Stop();
	uint32 codeHash = 0;
	for (uint32 i = 0; i < ppcRecFunc->x86Size; i++)
	{
		codeHash = _rotr(codeHash, 3);
		codeHash += ((uint8*)ppcRecFunc->x86Code)[i];
	}
	cemuLog_log(LogType::Force, "[Recompiler] PPC 0x{:08x} -> x64: 0x{:x} Took {:.4}ms | Size {:04x} CodeHash {:08x}", (uint32)ppcRecFunc->ppcAddress, (uint64)(uintptr_t)ppcRecFunc->x86Code, bt.GetElapsedMilliseconds(), ppcRecFunc->x86Size, codeHash);
#endif

	return ppcRecFunc;
}

bool PPCRecompiler_NativeRegisterAllocatorPass(ppcImlGenContext_t& ppcImlGenContext)
{
	IMLRegisterAllocatorParameters raParam;

	for (auto& it : ppcImlGenContext.mappedRegs)
		raParam.regIdToName.try_emplace(it.second.GetRegID(), it.first);

#if defined(ARCH_X86_64)
	auto& gprPhysPool = raParam.GetPhysRegPool(IMLRegFormat::I64);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RAX);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RDX);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RBX);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RBP);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RSI);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RDI);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_R8);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_R9);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_R10);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_R11);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_R12);
	gprPhysPool.SetAvailable(IMLArchX86::PHYSREG_GPR_BASE + X86_REG_RCX);

	// add XMM registers, except XMM15 which is the temporary register
	auto& fprPhysPool = raParam.GetPhysRegPool(IMLRegFormat::F64);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 0);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 1);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 2);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 3);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 4);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 5);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 6);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 7);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 8);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 9);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 10);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 11);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 12);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 13);
	fprPhysPool.SetAvailable(IMLArchX86::PHYSREG_FPR_BASE + 14);
#elif defined(__aarch64__)
	auto& gprPhysPool = raParam.GetPhysRegPool(IMLRegFormat::I64);
	for (auto i = IMLArchAArch64::PHYSREG_GPR_BASE; i < IMLArchAArch64::PHYSREG_GPR_BASE + IMLArchAArch64::PHYSREG_GPR_COUNT; i++)
	{
		if (i == IMLArchAArch64::PHYSREG_GPR_BASE + 18)
			continue; // Skip reserved platform register
		gprPhysPool.SetAvailable(i);
	}

	auto& fprPhysPool = raParam.GetPhysRegPool(IMLRegFormat::F64);
	for (auto i = IMLArchAArch64::PHYSREG_FPR_BASE; i < IMLArchAArch64::PHYSREG_FPR_BASE + IMLArchAArch64::PHYSREG_FPR_COUNT; i++)
		fprPhysPool.SetAvailable(i);
#endif

	return IMLRegisterAllocator_AllocateRegisters(&ppcImlGenContext, raParam);
}

bool PPCRecompiler_ApplyIMLPasses(ppcImlGenContext_t& ppcImlGenContext)
{
	// isolate entry points from function flow (enterable segments must not be the target of any other segment)
	// this simplifies logic during register allocation
	PPCRecompilerIML_isolateEnterableSegments(&ppcImlGenContext);

	// merge certain float load+store patterns
	IMLOptimizer_OptimizeDirectFloatCopies(&ppcImlGenContext);
	// delay byte swapping for certain load+store patterns
	IMLOptimizer_OptimizeDirectIntegerCopies(&ppcImlGenContext);

	IMLOptimizer_StandardOptimizationPass(ppcImlGenContext);

	IMLOptimizer_OptimizeSinglePrecisionStores(ppcImlGenContext);

	if (!PPCRecompiler_NativeRegisterAllocatorPass(ppcImlGenContext))
	{
		cemuLog_log(LogType::Force, "[recompiler] {:08x} stays with the interpreter: its registers could not be allocated", ppcImlGenContext.debug_entryPPCAddress);
		return false;
	}

#if defined(ARCH_X86_64) && (defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST))
	IMLOptimizer_ps5AfterRegisterAllocation(ppcImlGenContext);
#endif

	return true;
}

// on false the function was not taken and is still the caller's
bool PPCRecompiler_makeRecompiledFunctionActive(uint32 initialEntryPoint, PPCFunctionBoundaryTracker::PPCRange_t& range, PPCRecFunction_t* ppcRecFunc, std::vector<std::pair<MPTR, uint32>>& entryPoints, uint64 beganAt)
{
	// update jump table
	s_ppcRecompilerState.recompilerSpinlock.lock();

	auto& initialEntry = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[initialEntryPoint / 4];
	// the entry point got code in the meantime, from another function it is part of
	if (initialEntry != PPCRecompiler_leaveRecompilerCode_visited && initialEntry != PPCRecompiler_leaveRecompilerCode_unvisited)
	{
		s_ppcRecompilerState.recompilerSpinlock.unlock();
		return false;
	}

	// check if the code got invalidated during the time it took to recompile it
	bool isInvalidated = false;
	for (auto& invRange : s_ppcRecompilerState.invalidationRanges)
	{
		if (invRange.index < beganAt)
			continue; // before this compile read the code
		MPTR rStartAddr = invRange.startAddress;
		MPTR rEndAddr = rStartAddr + invRange.size;
		for (auto& recFuncRange : ppcRecFunc->list_ranges)
		{
			if (recFuncRange.ppcAddress < (rEndAddr) && (recFuncRange.ppcAddress + recFuncRange.ppcSize) > rStartAddr)
			{
				isInvalidated = true;
				break;
			}
		}
	}
	if (isInvalidated)
	{
		// queue it again when it is reached again: left as visited it would stay on the interpreter for good
		initialEntry = PPCRecompiler_leaveRecompilerCode_unvisited;
		s_ppcRecompilerState.recompilerSpinlock.unlock();
		return false;
	}

	// update jump table and remember which entries we updated
	cemu_assert_debug(ppcRecFunc->jumpTableEntries.empty());
	for (auto& itr : entryPoints)
	{
		ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[itr.first / 4] = (PPCREC_JUMP_ENTRY)((uint8*)ppcRecFunc->x86Code + itr.second);
		ppcRecFunc->jumpTableEntries.emplace_back(itr.first, ((uint8*)ppcRecFunc->x86Code + itr.second));
	}

	// due to inlining, some entrypoints can get optimized away
	// therefore we reset all addresses that are still marked as visited (but not recompiled)
	// we dont remove the addresses from the queue but any address thats not marked as visited won't get recompiled
	// if they are reachable, the interpreter will queue them again
	for (uint32 v = range.startAddress; v < (range.startAddress + range.length); v += 4)
	{
		auto funcPtr = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[v / 4];
		if (funcPtr == PPCRecompiler_leaveRecompilerCode_visited)
			ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[v / 4] = PPCRecompiler_leaveRecompilerCode_unvisited;
	}

	// register ranges
	for (auto& r : ppcRecFunc->list_ranges)
	{
		r.storedRange = s_ppcRecompilerState.functionStorage.storeRange(ppcRecFunc, r.ppcAddress, r.ppcAddress + r.ppcSize);
	}
#if defined(__PROSPERO__)
	ps5::profiler::GameFunctionMade(ppcRecFunc->x86Code, ppcRecFunc->x86Size, ppcRecFunc->ppcAddress);
#endif
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	return true;
}

// The cases of a switch are only reached through a table of addresses, so no branch names them, and each would have the
// whole function compiled again once it is reached. Compilers build the table's address from two halves (ADDIS and ADDI,
// ORI or LWZ): of those in the function, the ones that lead to a row of addresses near its code are its tables. A table that
// is missed costs time, and one that is none gives an entry point that is never used.
static std::set<MPTR> PPCRecompiler_findJumpTableTargets(const std::vector<PPCFunctionBoundaryTracker::PPCRange_t>& ranges)
{
	constexpr uint32 MAX_DISTANCE = 0x10000, MIN_CASES = 4;
	std::set<MPTR> targets;
	uint32 maxCases = 0; // by the bounds check (CMPLWI) before each jump
	uint32 lowest = 0xFFFFFFFF, highest = 0;
	for (const auto& range : ranges)
	{
		lowest = std::min(lowest, range.startAddress);
		highest = std::max(highest, range.getEndAddress());
		for (uint32 address = range.startAddress; address < range.getEndAddress(); address += 4)
		{
			if (memory_readU32(address) != 0x4E800420) // BCTR
				continue;
			// a call of another library or module jumps to an address that the code has as a constant
			const uint32 mtctr = address >= range.startAddress + 8 ? memory_readU32(address - 4) : 0;
			const uint32 setter = mtctr != 0 ? memory_readU32(address - 8) : 0;
			if ((mtctr & 0xFC1FFFFF) == 0x7C0903A6 && (setter >> 26) == 14 && ((setter ^ mtctr) & 0x03E00000) == 0)
				continue;
			uint32 cases = 1024;
			for (uint32 before = address; before > range.startAddress && address - before < 64; before -= 4)
			{
				const uint32 opcode = memory_readU32(before - 4);
				if ((opcode >> 26) != 10 || (opcode & 0xFFFF) >= cases)
					continue;
				cases = (opcode & 0xFFFF) + 1;
				break;
			}
			maxCases = std::max(maxCases, cases);
		}
	}
	if (maxCases == 0)
		return targets;
	lowest = lowest > MAX_DISTANCE ? lowest - MAX_DISTANCE : 0;
	highest += MAX_DISTANCE;
	std::set<MPTR> tables;
	for (const auto& range : ranges)
	{
		std::array<uint32, 32> upper{}, upperAt{};
		for (uint32 address = range.startAddress; address < range.getEndAddress(); address += 4)
		{
			const uint32 opcode = memory_readU32(address);
			const uint32 rD = (opcode >> 21) & 31, rA = (opcode >> 16) & 31;
			const uint32 op = opcode >> 26;
			if ((op == 14 || op == 32) && rA != 0 && upperAt[rA] != 0 && address - upperAt[rA] <= 64) // ADDI, LWZ
				tables.emplace(upper[rA] + (uint32)(sint32)(sint16)opcode);
			else if (op == 24 && upperAt[rD] != 0 && address - upperAt[rD] <= 64) // ORI, from rD
				tables.emplace(upper[rD] | (opcode & 0xFFFF));
			// from here on the register holds something else
			if (op == 15) // ADDIS
			{
				upper[rD] = opcode << 16;
				upperAt[rD] = address;
			}
			else if (op == 7 || op == 8 || (op >= 12 && op <= 14) || (op >= 32 && op <= 35) || (op >= 40 && op <= 43)) // the immediate ones and the loads
				upperAt[rD] = 0;
			else if (op >= 20 && op <= 29) // the logical ones and the rotates, into rA
				upperAt[rA] = 0;
		}
	}
	for (auto it = tables.begin(); it != tables.end(); ++it)
	{
		const MPTR table = *it;
		const uint32 limit = std::next(it) == tables.end() ? maxCases : std::min<uint32>(maxCases, (*std::next(it) - table) / 4);
		for (const uint32 base : {0u, table}) // of addresses, or of distances from the table
		{
			std::vector<MPTR> cases;
			while (cases.size() < limit && (table & 3) == 0 && memory_isAddressRangeAccessible(table + (uint32)cases.size() * 4, 4))
			{
				const MPTR target = base + memory_readU32(table + (uint32)cases.size() * 4);
				if ((target & 3) != 0 || target < lowest || target >= highest || !memory_isAddressRangeAccessible(target, 4) || (memory_readU32(target) >> 26) == 0)
					break;
				cases.emplace_back(target);
			}
			if (cases.size() >= MIN_CASES)
				targets.insert(cases.begin(), cases.end());
		}
	}
	return targets;
}

// onlyThis: without what its jump tables lead to
// mostBytes: a longer one is left as if it had not been asked for
void PPCRecompiler_recompileAtAddress(uint32 address, uint64 beganAt, size_t worker, bool onlyThis, uint32 mostBytes)
{
	// get size
	PPCFunctionBoundaryTracker funcBoundaries;
	funcBoundaries.trackStartPoint(address);
	// get range that encompasses address
	PPCFunctionBoundaryTracker::PPCRange_t range;
	if (funcBoundaries.getRangeForAddress(address, range) == false)
	{
		cemu_assert_debug(false);
	}

	// todo - use info from previously compiled ranges to determine full size of this function (and merge all the entryAddresses)

	// collect all currently known entry points for this range
	std::set<uint32> entryAddresses;
	entryAddresses.emplace(address);
	// a function with a switch can be hundreds of ranges, all of which are compiled for each entry point
	auto ranges = funcBoundaries.GetRanges();
	if (!onlyThis)
	{
		const auto targets = PPCRecompiler_findJumpTableTargets(ranges);
		if (!targets.empty())
		{
			funcBoundaries.trackMoreTargets(targets);
			ranges = funcBoundaries.GetRanges();
			funcBoundaries.getRangeForAddress(address, range);
			entryAddresses.insert(targets.begin(), targets.end());
		}
	}

	const uint32 length = std::accumulate(ranges.begin(), ranges.end(), 0u, [](uint32 sum, const auto& r) { return sum + r.length; });
	s_ppcRecompilerState.recompilerSpinlock.lock();
	if (length > mostBytes)
	{
		auto& entry = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[address / 4];
		if (entry == PPCRecompiler_leaveRecompilerCode_visited)
			entry = PPCRecompiler_leaveRecompilerCode_unvisited;
		s_ppcRecompilerState.recompilerSpinlock.unlock();
		return;
	}
	for (size_t i = 0; i < PPCREC_WORKER_COUNT; i++)
	{
		const auto& others = s_ppcRecompilerState.workerRanges[i];
		if (i != worker && std::any_of(others.begin(), others.end(), [address](const auto& other) { return address >= other.startAddress && address < other.getEndAddress(); }))
		{
			// another thread compiles this code right now: see first what it leaves over
			s_ppcRecompilerState.workerWaiting[i].emplace_back(address);
			s_ppcRecompilerState.recompilerSpinlock.unlock();
			return;
		}
	}
	// what else is queued of this function goes along, each would compile all of it again. They stay queued, and are
	// passed over there once they have code
	uint32 allBytes = 0;
	for (const auto& r : ranges)
	{
		allBytes += r.length;
		for (uint32 v = r.startAddress; v < r.getEndAddress(); v += 4)
		{
			if (!onlyThis && ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[v / 4] == PPCRecompiler_leaveRecompilerCode_visited)
				entryAddresses.emplace(v);
		}
	}
	s_ppcRecompilerState.workerRanges[worker] = std::move(ranges);
	s_ppcRecompilerState.recompilerSpinlock.unlock();

	std::vector<std::pair<MPTR, uint32>> functionEntryPoints;
#if defined(__PROSPERO__)
	const bool behindGame = worker != 0;
	if (behindGame)
		CemuPS5_RunBehindGame(true);
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const auto compileStart = std::chrono::steady_clock::now();
#endif
	PPCRecFunction_t* func = PPCRecompiler_recompileFunction(range, entryAddresses, functionEntryPoints, funcBoundaries);
#if defined(__PROSPERO__)
	if (behindGame)
		CemuPS5_RunBehindGame(false); // before the lock is taken
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const auto compileMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - compileStart).count();
	if (compileMs >= 200)
		cemuLog_log(LogType::Force, "[recompiler] {:08x} and the {} bytes it leads to, with {} entry points, took {} ms", address, allBytes, entryAddresses.size(), compileMs);
#endif
	if (!func)
	{
		if (!onlyThis && entryAddresses.size() > 1) // one of the other places may be what can't be compiled
			PPCRecompiler_recompileAtAddress(address, beganAt, worker, true);
		return; // recompilation failed
	}
	if (!PPCRecompiler_makeRecompiledFunctionActive(address, range, func, functionEntryPoints, beganAt))
		delete func;
}

// drops the invalidations that no compile in progress can have missed; the lock is held
static void PPCRecompiler_forgetOldInvalidations()
{
	const uint64 oldest = *std::min_element(s_ppcRecompilerState.workerBeganAt.begin(), s_ppcRecompilerState.workerBeganAt.end());
	std::erase_if(s_ppcRecompilerState.invalidationRanges, [oldest](const ppcInvalidationRange& range) { return range.index < oldest; });
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: how far the queue is behind the game, every 30 seconds while there is something to say
static void PPCRecompiler_reportQueue(std::chrono::steady_clock::time_point& lastReport)
{
	const auto now = std::chrono::steady_clock::now();
	const uint32 ms = (uint32)std::chrono::duration_cast<std::chrono::milliseconds>(now - lastReport).count();
	if (ms < 30000)
		return;
	lastReport = now;
	s_ppcRecompilerState.recompilerSpinlock.lock();
	const size_t waiting = s_ppcRecompilerState.targetQueue.size();
	const uint32 longestQueue = std::exchange(s_ppcRecompilerState.statLongestQueue, (uint32)waiting);
	const uint32 functions = std::exchange(s_ppcRecompilerState.statFunctions, 0);
	const uint64 compileUs = std::exchange(s_ppcRecompilerState.statCompileUs, 0);
	const uint64 longestUs = std::exchange(s_ppcRecompilerState.statLongestUs, 0);
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	if (functions >= 20)
		cemuLog_log(LogType::Force, "[recompiler] {} functions in {:.1f} s: {:.1f} s of work on {} threads, longest {:.1f} ms; at most {} waited, {} wait now", functions, ms / 1000.0,
					compileUs / 1000000.0, PPCREC_WORKER_COUNT, longestUs / 1000.0, longestQueue, waiting);
}
#endif

// a longer function takes seconds, which the title's end would have to wait for: it gets its code when the game reaches it
static constexpr uint32 PPCREC_AHEAD_MOST_BYTES = 32 * 1024;

// the next function no code was made for yet, flagged as visited; the lock is held
static MPTR PPCRecompiler_takeAhead()
{
	auto& state = s_ppcRecompilerState;
	while (state.aheadNext < state.ahead.size())
	{
		const MPTR address = state.ahead[state.aheadNext++];
		if (state.aheadNext == state.ahead.size())
			cemuLog_log(LogType::Force, "[recompiler] ahead of the game: {} functions compiled in {:.1f} s, {:.1f} s of work; {} had code already", state.aheadCompiled,
						std::chrono::duration<double>(std::chrono::steady_clock::now() - state.aheadBegan).count(), state.aheadUs / 1000000.0, state.ahead.size() - state.aheadCompiled);
		auto& entry = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[address / 4];
		if (entry != PPCRecompiler_leaveRecompilerCode_unvisited)
			continue;
		entry = PPCRecompiler_leaveRecompilerCode_visited;
		return address;
	}
	return MPTR_NULL;
}

void PPCRecompiler_thread(size_t worker)
{
	SetThreadName("PPCRecompiler");
#if PPCREC_FORCE_SYNCHRONOUS_COMPILATION
	return;
#endif
	auto lastReport = std::chrono::steady_clock::now();

	while (true)
	{
        if(s_ppcRecompilerState.workerThreadStopSignal)
            return;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		// asynchronous recompilation:
		// 1) take address from queue
		// 2) check if address is still marked as visited
		// 3) if yes -> calculate size, gather all entry points, recompile and update jump table
		while (true)
		{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (worker == 0)
				PPCRecompiler_reportQueue(lastReport);
#endif
			s_ppcRecompilerState.recompilerSpinlock.lock();
			MPTR enterAddress;
			const bool isAhead = s_ppcRecompilerState.targetQueue.empty();
			if (isAhead)
			{
				// the first thread stays free for what the game reaches
				enterAddress = worker != 0 ? PPCRecompiler_takeAhead() : MPTR_NULL;
				if (enterAddress == MPTR_NULL)
				{
					s_ppcRecompilerState.recompilerSpinlock.unlock();
					break;
				}
			}
			else
			{
				enterAddress = s_ppcRecompilerState.targetQueue.front();
				s_ppcRecompilerState.targetQueue.pop();
			}

			auto funcPtr = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[enterAddress / 4];
			if (funcPtr != PPCRecompiler_leaveRecompilerCode_visited)
			{
				// only recompile functions if marked as visited
				s_ppcRecompilerState.recompilerSpinlock.unlock();
				continue;
			}
			const uint64 beganAt = s_ppcRecompilerState.invalidationCount;
			s_ppcRecompilerState.workerBeganAt[worker] = beganAt;
			s_ppcRecompilerState.recompilerSpinlock.unlock();

			const auto start = std::chrono::steady_clock::now();
			PPCRecompiler_recompileAtAddress(enterAddress, beganAt, worker, false, isAhead ? PPCREC_AHEAD_MOST_BYTES : 0xFFFFFFFF);
			const uint64 us = (uint64)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();

			s_ppcRecompilerState.recompilerSpinlock.lock();
			s_ppcRecompilerState.workerBeganAt[worker] = PPCREC_WORKER_IDLE;
			s_ppcRecompilerState.workerRanges[worker].clear();
			for (MPTR waiting : s_ppcRecompilerState.workerWaiting[worker])
			{
				auto& entry = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[waiting / 4];
				if (entry != PPCRecompiler_leaveRecompilerCode_visited && entry != PPCRecompiler_leaveRecompilerCode_unvisited)
					continue; // it has code now
				entry = PPCRecompiler_leaveRecompilerCode_visited;
				s_ppcRecompilerState.targetQueue.emplace(waiting);
			}
			s_ppcRecompilerState.workerWaiting[worker].clear();
			PPCRecompiler_forgetOldInvalidations();
			if (isAhead)
			{
				s_ppcRecompilerState.aheadCompiled++;
				s_ppcRecompilerState.aheadUs += us;
				s_ppcRecompilerState.recompilerSpinlock.unlock();
				if (s_ppcRecompilerState.workerThreadStopSignal)
					return;
				continue;
			}
			s_ppcRecompilerState.statFunctions++;
			s_ppcRecompilerState.statCompileUs += us;
			s_ppcRecompilerState.statLongestUs = std::max(s_ppcRecompilerState.statLongestUs, us);
			s_ppcRecompilerState.recompilerSpinlock.unlock();
			if(s_ppcRecompilerState.workerThreadStopSignal)
				return;
		}
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: finds the functions of all loaded modules, for the recompiler to compile while the game loads. A function that gets its code
// only once the game has reached it runs in the interpreter until then, and a game reaches tens of thousands in its first minutes.
// They are where a BL in the code leads to, and an address in the data or one the code makes of two halves (ADDIS and ADDI or
// ORI), from which a call through a register gets it.
void PPCRecompiler_ps5CompileAhead()
{
	if (!s_ppcRecompilerState.initialized)
		return;
	const auto start = std::chrono::steady_clock::now();
	struct Range
	{
		uint32 begin, end;
	};
	std::vector<Range> text, data;
	for (const RPLModule* module : RPLLoader_GetModuleList())
	{
		text.push_back({module->regionMappingBase_text.GetMPTR(), module->regionMappingBase_text.GetMPTR() + module->regionSize_text});
		data.push_back({module->regionMappingBase_data, module->regionMappingBase_data + module->regionSize_data});
	}
	const auto inText = [&text](uint32 address) {
		return (address & 3) == 0 && std::any_of(text.begin(), text.end(), [address](const Range& range) { return address >= range.begin && address < range.end; });
	};
	const auto isCallable = [&inText](uint32 address) { // or an import's stub
		return inText(address) || mmuRange_TRAMPOLINE_AREA.containsAddress(address);
	};
	std::vector<MPTR> functions;
	const auto addPointer = [&](uint32 target) {
		if (!inText(target) || !inText(target - 4))
			return;
		// a function starts after the end of another; the cases of a switch don't, and there are as many of them
		const uint32 before = memory_readU32(target - 4);
		if (before == 0x4E800020 || before == 0x4E800420 || before == 0x60000000 || before == 0 || (before & 0xFC000003) == 0x48000000) // BLR, BCTR, NOP, B
			functions.push_back(target);
	};
	for (const Range& range : text)
	{
		std::array<uint32, 32> upper{}, upperAt{};
		for (uint32 address = range.begin; address + 4 <= range.end; address += 4)
		{
			const uint32 opcode = memory_readU32(address);
			const uint32 op = opcode >> 26, rD = (opcode >> 21) & 31, rA = (opcode >> 16) & 31;
			if ((opcode & 0xFC000003) == 0x48000001) // BL
			{
				const uint32 target = address + (((sint32)(opcode << 6) >> 6) & ~3);
				if (isCallable(target))
					functions.push_back(target);
			}
			else if (op == 15 && rA == 0) // LIS
			{
				upper[rD] = opcode << 16;
				upperAt[rD] = address;
			}
			else if (op == 14 && upperAt[rA] != 0 && address - upperAt[rA] <= 128) // ADDI
				addPointer(upper[rA] + (uint32)(sint32)(sint16)opcode);
			else if (op == 24 && upperAt[rD] != 0 && address - upperAt[rD] <= 128) // ORI, from rD
				addPointer(upper[rD] | (opcode & 0xFFFF));
		}
	}
	for (const Range& range : data)
	{
		for (uint32 address = range.begin; address + 4 <= range.end; address += 4)
			addPointer(memory_readU32(address));
	}
	// what is no code (an import's stub that was never filled in, data that reads like a BL) is left to the game
	std::erase_if(functions, [](MPTR address) { return memory_readU32(address) == 0; });
	std::sort(functions.begin(), functions.end());
	functions.erase(std::unique(functions.begin(), functions.end()), functions.end());
	cemuLog_log(LogType::Force, "[recompiler] ahead of the game: {} functions found in {} modules in {} ms", functions.size(), text.size(),
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
	s_ppcRecompilerState.recompilerSpinlock.lock();
	s_ppcRecompilerState.ahead = std::move(functions);
	s_ppcRecompilerState.aheadNext = 0;
	s_ppcRecompilerState.aheadCompiled = 0;
	s_ppcRecompilerState.aheadUs = 0;
	s_ppcRecompilerState.aheadBegan = std::chrono::steady_clock::now();
	s_ppcRecompilerState.recompilerSpinlock.unlock();
}
#endif

#define PPC_REC_ALLOC_BLOCK_SIZE	(4*1024*1024) // 4MB

constexpr uint32 PPCRecompiler_GetNumAddressSpaceBlocks()
{
    return (MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE + PPC_REC_ALLOC_BLOCK_SIZE - 1) / PPC_REC_ALLOC_BLOCK_SIZE;
}

std::bitset<PPCRecompiler_GetNumAddressSpaceBlocks()> ppcRecompiler_reservedBlockMask;

void PPCRecompiler_reserveLookupTableBlock(uint32 offset)
{
	uint32 blockIndex = offset / PPC_REC_ALLOC_BLOCK_SIZE;
	offset = blockIndex * PPC_REC_ALLOC_BLOCK_SIZE;

	if (ppcRecompiler_reservedBlockMask[blockIndex])
		return;
	ppcRecompiler_reservedBlockMask[blockIndex] = true;

	void* p = MemMapper::AllocateMemory(&(ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[offset/4]), (PPC_REC_ALLOC_BLOCK_SIZE/4)*sizeof(void*), MemMapper::PAGE_PERMISSION::P_RW, true);
	if( !p )
	{
		cemuLog_log(LogType::Force, "Failed to allocate memory for recompiler (0x{:08x})", offset);
		cemu_assert(false);
		return;
	}
	for(uint32 i=0; i<PPC_REC_ALLOC_BLOCK_SIZE/4; i++)
	{
		ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[offset/4+i] = PPCRecompiler_leaveRecompilerCode_unvisited;
	}
}

void PPCRecompiler_allocateRange(uint32 startAddress, uint32 size)
{
	if (ppcRecompilerInstanceData == nullptr)
		return;
	uint32 endAddress = (startAddress + size + PPC_REC_ALLOC_BLOCK_SIZE - 1) & ~(PPC_REC_ALLOC_BLOCK_SIZE-1);
	startAddress = (startAddress) & ~(PPC_REC_ALLOC_BLOCK_SIZE-1);
	startAddress = std::min(startAddress, (uint32)MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE);
	endAddress = std::min(endAddress, (uint32)MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE);
	for (uint32 i = startAddress; i < endAddress; i += PPC_REC_ALLOC_BLOCK_SIZE)
	{
		PPCRecompiler_reserveLookupTableBlock(i);
	}
}

bool PPCRecompiler_findFuncRanges(uint32 addr, ppcRecompilerFuncRange* rangesOut, size_t* countInOut)
{
	s_ppcRecompilerState.recompilerSpinlock.lock();
	size_t countIn = *countInOut;
	size_t countOut = 0;

	s_ppcRecompilerState.functionStorage.findRanges(addr, addr + 4, [rangesOut, countIn, &countOut](uint32 start, uint32 end, PPCRecFunction_t* func)
	{
		if (countOut < countIn)
		{
			rangesOut[countOut].ppcStart = start;
			rangesOut[countOut].ppcSize = (end-start);
			rangesOut[countOut].x86Start = func->x86Code;
			rangesOut[countOut].x86Size = func->x86Size;
		}
		countOut++;
	}
	);
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	*countInOut = countOut;
	if (countOut > countIn)
		return false;
	return true;
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: for the CPU test: true while a function waits for its compile or is in one
bool PPCRecompiler_ps5IsBusy()
{
	s_ppcRecompilerState.recompilerSpinlock.lock();
	const auto& began = s_ppcRecompilerState.workerBeganAt;
	const bool busy = !s_ppcRecompilerState.targetQueue.empty() || std::any_of(began.begin(), began.end(), [](uint64 at) { return at != PPCREC_WORKER_IDLE; });
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	return busy;
}

// PS5: for a core that stays in this function (diag/StuckCore.cpp). Without its code the next jump to it leaves the recompiler,
// so the loop ends its time slice in the interpreter, too, until the function is compiled again.
bool PPCRecompiler_ps5CheckEveryJump(uint32 ppcAddress)
{
	if (!s_ppcRecompilerState.initialized)
		return false;
	s_ppcRecompilerState.recompilerSpinlock.lock();
	auto& functions = s_ppcRecompilerState.checkEveryJump;
	const bool added = std::find(functions.begin(), functions.end(), ppcAddress) == functions.end();
	if (added)
		functions.push_back(ppcAddress);
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	if (added)
		PPCRecompiler_invalidateRange(ppcAddress, ppcAddress + 4);
	return added;
}

// PS5: from a signal handler (the crash report): try_lock only, the storage scanned without allocating
int PPCRecompiler_ps5FindFunctionByHostAddress(uintptr_t hostAddress, uint32* ppcAddress, uint32* ppcSize, uintptr_t* hostCode, size_t* hostSize)
{
	if (!s_ppcRecompilerState.initialized.load(std::memory_order_relaxed))
		return -2;
	bool locked = false;
	for (int attempt = 0; attempt < 1000 && !locked; attempt++)
		locked = s_ppcRecompilerState.recompilerSpinlock.try_lock();
	if (!locked)
		return -1;
	uint32 rangeStart = 0, rangeEnd = 0;
	PPCRecFunction_t* func = nullptr;
	const bool found = s_ppcRecompilerState.functionStorage.findFirstByData([hostAddress](const PPCRecFunction_t* f) {
		const uintptr_t code = (uintptr_t)f->x86Code;
		return code != 0 && hostAddress >= code && hostAddress - code < f->x86Size;
	}, rangeStart, rangeEnd, func);
	if (found)
	{
		*ppcAddress = func->ppcAddress;
		*ppcSize = func->ppcSize;
		*hostCode = (uintptr_t)func->x86Code;
		*hostSize = func->x86Size;
	}
	s_ppcRecompilerState.recompilerSpinlock.unlock();
	return found ? 1 : 0;
}
#endif

extern "C" DLLEXPORT uintptr_t* PPCRecompiler_getJumpTableBase()
{
	if (ppcRecompilerInstanceData == nullptr)
		return nullptr;
	return (uintptr_t*)ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable;
}

void PPCRecompiler_deleteFunction(PPCRecFunction_t* func)
{
	cemu_assert_debug(s_ppcRecompilerState.recompilerSpinlock.is_locked());
	// unlink entrypoints from JumpTable
	for (auto& entrypoint : func->jumpTableEntries)
	{
		if (ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[entrypoint.ppcAddr / 4] == entrypoint.hostEntrypoint)
			ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[entrypoint.ppcAddr / 4] = PPCRecompiler_leaveRecompilerCode_unvisited;
	}
	// delete from storage
	for (auto& r : func->list_ranges)
	{
		if(r.storedRange)
			s_ppcRecompilerState.functionStorage.deleteRange(r.storedRange);
		r.storedRange = nullptr;
	}
	// todo - free x86 code
	delete func;
}

void PPCRecompiler_invalidateRange(uint32 startAddr, uint32 endAddr)
{
	if (!s_ppcRecompilerState.initialized)
		return;
	if (startAddr >= PPC_REC_CODE_AREA_SIZE)
		return;
	cemu_assert_debug(endAddr >= startAddr);

	s_ppcRecompilerState.recompilerSpinlock.lock();

	uint32 rStart;
	uint32 rEnd;
	PPCRecFunction_t* rFunc;
	// delete functions which intersect the invalidated range
	while (s_ppcRecompilerState.functionStorage.findFirstRange(startAddr, endAddr, rStart, rEnd, rFunc))
		PPCRecompiler_deleteFunction(rFunc);
	// add entry to invalidation queue, this is used to invalidate functions for which recompilation has already started
	s_ppcRecompilerState.invalidationRanges.emplace_back(startAddr, endAddr-startAddr, s_ppcRecompilerState.invalidationCount++);
	PPCRecompiler_forgetOldInvalidations();

	s_ppcRecompilerState.recompilerSpinlock.unlock();
}

#if defined(ARCH_X86_64)
void PPCRecompiler_initPlatform()
{
	ppcRecompilerInstanceData->_x64XMM_xorNegateMaskBottom[0] = 1ULL << 63ULL;
	ppcRecompilerInstanceData->_x64XMM_xorNegateMaskBottom[1] = 0ULL;
	ppcRecompilerInstanceData->_x64XMM_xorNegateMaskPair[0] = 1ULL << 63ULL;
	ppcRecompilerInstanceData->_x64XMM_xorNegateMaskPair[1] = 1ULL << 63ULL;
	ppcRecompilerInstanceData->_x64XMM_xorNOTMask[0] = 0xFFFFFFFFFFFFFFFFULL;
	ppcRecompilerInstanceData->_x64XMM_xorNOTMask[1] = 0xFFFFFFFFFFFFFFFFULL;
	ppcRecompilerInstanceData->_x64XMM_andAbsMaskBottom[0] = ~(1ULL << 63ULL);
	ppcRecompilerInstanceData->_x64XMM_andAbsMaskBottom[1] = ~0ULL;
	ppcRecompilerInstanceData->_x64XMM_andAbsMaskPair[0] = ~(1ULL << 63ULL);
	ppcRecompilerInstanceData->_x64XMM_andAbsMaskPair[1] = ~(1ULL << 63ULL);
	ppcRecompilerInstanceData->_x64XMM_andFloatAbsMaskBottom[0] = ~(1 << 31);
	ppcRecompilerInstanceData->_x64XMM_andFloatAbsMaskBottom[1] = 0xFFFFFFFF;
	ppcRecompilerInstanceData->_x64XMM_andFloatAbsMaskBottom[2] = 0xFFFFFFFF;
	ppcRecompilerInstanceData->_x64XMM_andFloatAbsMaskBottom[3] = 0xFFFFFFFF;
	ppcRecompilerInstanceData->_x64XMM_constDouble2p149[0] = 0x1p149;
	ppcRecompilerInstanceData->_x64XMM_constDouble2p149[1] = 0.0;
	ppcRecompilerInstanceData->_x64XMM_constDouble1_1[0] = 1.0;
	ppcRecompilerInstanceData->_x64XMM_constDouble1_1[1] = 1.0;
	ppcRecompilerInstanceData->_x64XMM_constDouble0_0[0] = 0.0;
	ppcRecompilerInstanceData->_x64XMM_constDouble0_0[1] = 0.0;
	ppcRecompilerInstanceData->_x64XMM_constFloat0_0[0] = 0.0f;
	ppcRecompilerInstanceData->_x64XMM_constFloat0_0[1] = 0.0f;
	ppcRecompilerInstanceData->_x64XMM_constFloat1_1[0] = 1.0f;
	ppcRecompilerInstanceData->_x64XMM_constFloat1_1[1] = 1.0f;
	*(uint32*)&ppcRecompilerInstanceData->_x64XMM_constFloatMin[0] = 0x00800000;
	*(uint32*)&ppcRecompilerInstanceData->_x64XMM_constFloatMin[1] = 0x00800000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMask1[0] = 0x7F800000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMask1[1] = 0x7F800000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMask1[2] = 0x7F800000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMask1[3] = 0x7F800000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMaskResetSignBits[0] = ~0x80000000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMaskResetSignBits[1] = ~0x80000000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMaskResetSignBits[2] = ~0x80000000;
	ppcRecompilerInstanceData->_x64XMM_flushDenormalMaskResetSignBits[3] = ~0x80000000;

	// mxcsr
	ppcRecompilerInstanceData->_x64XMM_mxCsr_ftzOn = 0x1F80 | 0x8000;
	ppcRecompilerInstanceData->_x64XMM_mxCsr_ftzOff = 0x1F80;
	ppcRecompilerInstanceData->_x64_pextSingleMask = 0xC7FFFFFFE0000000ULL; // sign, exponent bit 62, then bits 58-29
	for (uint32 i = 0; i < 4; i++)
		ppcRecompilerInstanceData->_ps5ConditionFields[i] = 1u << (i * 8);
}
#else
void PPCRecompiler_initPlatform()
{

}
#endif

void PPCRecompiler_init()
{
	s_ppcRecompilerState.recompilerEnableCount = 0;
	if (ActiveSettings::GetCPUMode() == CPUMode::SinglecoreInterpreter)
	{
		cemuLog_log(LogType::Force, "Using singlecore interpreter");
		return;
	}
	if (LaunchSettings::ForceInterpreter() || LaunchSettings::ForceMultiCoreInterpreter())
	{
		cemuLog_log(LogType::Force, "Recompiler disabled. Command line --force-interpreter or force-multicore-interpreter was passed");
		return;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const bool ps5HasReservation = ppcRecompilerInstanceData != nullptr; // PS5: an earlier title's, whose table is mapped still (GuestMapper.h)
	if (!ps5HasReservation)
	{
		ppcRecompilerInstanceData = (PPCRecompilerInstanceData_t*)MemMapper::ReserveMemory(nullptr, sizeof(PPCRecompilerInstanceData_t), MemMapper::PAGE_PERMISSION::P_RW);
#else
	if (ppcRecompilerInstanceData)
	{
		MemMapper::FreeReservation(ppcRecompilerInstanceData, sizeof(PPCRecompilerInstanceData_t));
		ppcRecompilerInstanceData = nullptr;
	}
	cemuLog_logDebug(LogType::Force, "Reserving {}MB for recompiler instance data", (sint32)(sizeof(PPCRecompilerInstanceData_t) / 1024 / 1024));
	ppcRecompilerInstanceData = (PPCRecompilerInstanceData_t*)MemMapper::ReserveMemory(nullptr, sizeof(PPCRecompilerInstanceData_t), MemMapper::PAGE_PERMISSION::P_RW);
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		MemMapper::AllocateMemory(&(ppcRecompilerInstanceData->_x64XMM_xorNegateMaskBottom), sizeof(PPCRecompilerInstanceData_t) - offsetof(PPCRecompilerInstanceData_t, _x64XMM_xorNegateMaskBottom), MemMapper::PAGE_PERMISSION::P_RW, true);
	}
#else
	MemMapper::AllocateMemory(&(ppcRecompilerInstanceData->_x64XMM_xorNegateMaskBottom), sizeof(PPCRecompilerInstanceData_t) - offsetof(PPCRecompilerInstanceData_t, _x64XMM_xorNegateMaskBottom), MemMapper::PAGE_PERMISSION::P_RW, true);
#endif
#ifdef ARCH_X86_64
	PPCRecompilerX64Gen_generateRecompilerInterfaceFunctions();
#elif defined(__aarch64__)
	PPCRecompilerAArch64Gen_generateRecompilerInterfaceFunctions();
#endif
    PPCRecompiler_allocateRange(0, 0x1000); // the first entry is used for fallback to interpreter
    PPCRecompiler_allocateRange(mmuRange_TRAMPOLINE_AREA.getBase(), mmuRange_TRAMPOLINE_AREA.getSize());
    PPCRecompiler_allocateRange(mmuRange_CODECAVE.getBase(), mmuRange_CODECAVE.getSize());

    PPCRecompiler_initPlatform();

	cemuLog_log(LogType::Force, "Recompiler initialized");

	s_ppcRecompilerState.initialized = true;
	s_ppcRecompilerState.recompilerEnableCount = 1; // enabled

	// launch recompilation thread
    s_ppcRecompilerState.workerThreadStopSignal = false;
	s_ppcRecompilerState.workerBeganAt.fill(PPCREC_WORKER_IDLE);
	for (size_t i = 0; i < PPCREC_WORKER_COUNT; i++)
		s_ppcRecompilerState.workerThreads[i] = std::thread(PPCRecompiler_thread, i);
}

void PPCRecompiler_Shutdown()
{
    // shut down recompiler threads
    s_ppcRecompilerState.workerThreadStopSignal = true;
	for (auto& workerThread : s_ppcRecompilerState.workerThreads)
		if (workerThread.joinable())
			workerThread.join();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5::stuck::TitleEndStep("the recompiler's functions");
#endif
    // clean up queues
    while(!s_ppcRecompilerState.targetQueue.empty())
        s_ppcRecompilerState.targetQueue.pop();
    s_ppcRecompilerState.invalidationRanges.clear();
	s_ppcRecompilerState.ahead.clear();
	s_ppcRecompilerState.aheadNext = 0;
	s_ppcRecompilerState.checkEveryJump.clear();
	for (auto& waiting : s_ppcRecompilerState.workerWaiting)
		waiting.clear();
	for (auto& ranges : s_ppcRecompilerState.workerRanges)
		ranges.clear();
    // clean range store
	std::vector<PPCRecFunction_t*> functions;
	s_ppcRecompilerState.functionStorage.findRanges(0, PPC_REC_CODE_AREA_SIZE, [&functions](uint32, uint32, PPCRecFunction_t* func) { functions.push_back(func); });
    s_ppcRecompilerState.functionStorage.clear();
	std::sort(functions.begin(), functions.end()); // one with several ranges is there once for each
	functions.erase(std::unique(functions.begin(), functions.end()), functions.end());
	for (PPCRecFunction_t* func : functions)
		delete func;
	IMLRA_FreeRangePools();
	IMLMemory_FreeAll();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5::stuck::TitleEndStep("the recompiler's code and jump table");
#endif
#if defined(ARCH_X86_64)
	PPCRecompilerX64_freeExecutableMemory();
#endif
    // clean up memory
    uint32 numBlocks = PPCRecompiler_GetNumAddressSpaceBlocks();
    for(uint32 i=0; i<numBlocks; i++)
    {
        if(!ppcRecompiler_reservedBlockMask[i])
            continue;
        // deallocate
        uint64 offset = i * PPC_REC_ALLOC_BLOCK_SIZE;
        MemMapper::FreeMemory(&(ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[offset/4]), (PPC_REC_ALLOC_BLOCK_SIZE/4)*sizeof(void*), true);
        // mark as unmapped
        ppcRecompiler_reservedBlockMask[i] = false;
    }
	s_ppcRecompilerState.recompilerEnableCount = 0;
	s_ppcRecompilerState.initialized = false;
}

// For each Enable call, Disable needs to be called once and vice versa
void PPCRecompiler_Enable()
{
	if (s_ppcRecompilerState.initialized)
		s_ppcRecompilerState.recompilerEnableCount++;
}

void PPCRecompiler_Disable()
{
	if (s_ppcRecompilerState.initialized)
		s_ppcRecompilerState.recompilerEnableCount--;
}