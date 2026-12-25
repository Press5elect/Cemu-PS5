#include "../PPCState.h"
#include "PPCInterpreterInternal.h"
#include "PPCInterpreterHelper.h"

std::unordered_set<std::string> s_unsupportedHLECalls;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: each library function a title calls that Cemu does not have is in the log, once a title. Three
// cores can come here at once.
static std::mutex s_ps5UnsupportedLock;

void PPCInterpreter_ps5ForgetUnsupportedCalls()
{
	std::lock_guard lock(s_ps5UnsupportedLock);
	s_unsupportedHLECalls.clear();
}
#endif

void PPCInterpreter_handleUnsupportedHLECall(PPCInterpreter_t* hCPU)
{
	const char* libFuncName = (char*)memory_getPointerFromVirtualOffset(hCPU->instructionPointer + 8);
	std::string tempString = fmt::format("Unsupported lib call: {}", libFuncName);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	{
		std::lock_guard lock(s_ps5UnsupportedLock);
		if (s_unsupportedHLECalls.emplace(tempString).second)
			cemuLog_log(LogType::Force, "{}", tempString);
	}
#else
	if (s_unsupportedHLECalls.find(tempString) == s_unsupportedHLECalls.end())
	{
		cemuLog_log(LogType::UnsupportedAPI, "{}", tempString);
		s_unsupportedHLECalls.emplace(tempString);
	}
#endif
	hCPU->gpr[3] = 0;
	PPCInterpreter_nextInstruction(hCPU);
}

static constexpr size_t HLE_TABLE_CAPACITY = 0x4000;
HLECALL s_ppcHleTable[HLE_TABLE_CAPACITY]{};
sint32 s_ppcHleTableWriteIndex = 0;
std::mutex s_ppcHleTableMutex;

HLEIDX PPCInterpreter_registerHLECall(HLECALL hleCall, std::string hleName)
{
	std::unique_lock _l(s_ppcHleTableMutex);
	if (s_ppcHleTableWriteIndex >= HLE_TABLE_CAPACITY)
	{
		cemuLog_log(LogType::Force, "HLE table is full");
		cemu_assert(false);
	}
	for (sint32 i = 0; i < s_ppcHleTableWriteIndex; i++)
	{
		if (s_ppcHleTable[i] == hleCall)
		{
			return i;
		}
	}
	cemu_assert(s_ppcHleTableWriteIndex < HLE_TABLE_CAPACITY);
	s_ppcHleTable[s_ppcHleTableWriteIndex] = hleCall;
	HLEIDX funcIndex = s_ppcHleTableWriteIndex;
	s_ppcHleTableWriteIndex++;
	return funcIndex;
}

HLECALL PPCInterpreter_getHLECall(HLEIDX funcIndex)
{
	if (funcIndex < 0 || funcIndex >= HLE_TABLE_CAPACITY)
		return nullptr;
	return s_ppcHleTable[funcIndex];
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the last library calls of each core, for the crash report (diag/GuestCrash.cpp). A core's ring is
// written by its own host thread, but for the result of a call whose guest thread moved to another core;
// no lock is taken, and a result in the wrong place costs a wrong line in a report.
struct alignas(64) PS5LibCallRing // a cache line that two cores write goes back and forth between them
{
	uint32 next;
	alignas(64) PS5LibCall calls[kPS5LibCallCount];
};
static PS5LibCallRing s_ps5LibCalls[3];

PS5LibCallToken PPCInterpreter_ps5LibCallBegin(const PPCInterpreter_t* hCPU)
{
	const uint32 core = hCPU->spr.UPIR;
	if (core >= 3)
		return {};
	const uint32 number = s_ps5LibCalls[core].next++;
	s_ps5LibCalls[core].calls[number % kPS5LibCallCount] = {hCPU->instructionPointer, hCPU->spr.LR, hCPU->gpr[1], hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], 0, 0};
	return {core, number};
}

// hCPU: the core the guest thread is on after the call. Nothing is written once the entry is another call's.
void PPCInterpreter_ps5LibCallEnd(PS5LibCallToken token, const PPCInterpreter_t* hCPU)
{
	if (token.core >= 3 || s_ps5LibCalls[token.core].next - token.number > kPS5LibCallCount)
		return;
	PS5LibCall& call = s_ps5LibCalls[token.core].calls[token.number % kPS5LibCallCount];
	call.result = hCPU->gpr[3];
	call.returned = 1;
}

// back 0: the newest. false: there are no more.
bool PPCInterpreter_ps5GetLibCall(uint32 core, uint32 back, PS5LibCall& call)
{
	if (core >= 3 || back >= kPS5LibCallCount || back >= s_ps5LibCalls[core].next)
		return false;
	call = s_ps5LibCalls[core].calls[(s_ps5LibCalls[core].next - 1 - back) % kPS5LibCallCount];
	return true;
}
#endif

std::mutex s_hleLogMutex;

void PPCInterpreter_virtualHLE(PPCInterpreter_t* hCPU, unsigned int opcode)
{
	uint32 hleFuncId = opcode & 0xFFFF;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const PS5LibCallToken ps5Call = PPCInterpreter_ps5LibCallBegin(hCPU);
#endif
	if (hleFuncId == 0xFFD0) [[unlikely]]
	{
		s_hleLogMutex.lock();
		PPCInterpreter_handleUnsupportedHLECall(hCPU);
		s_hleLogMutex.unlock();
	}
	else
	{
		// os lib function
		auto hleCall = PPCInterpreter_getHLECall(hleFuncId);
		cemu_assert(hleCall);
		hleCall(hCPU);
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	PPCInterpreter_ps5LibCallEnd(ps5Call, PPCInterpreter_getCurrentInstance());
#endif
}
