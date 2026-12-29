#include "../PPCState.h"
#include "PPCInterpreterInternal.h"
#include "PPCInterpreterHelper.h"

std::unordered_set<std::string> s_unsupportedHLECalls;

void PPCInterpreter_virtualHLE(PPCInterpreter_t* hCPU, unsigned int opcode);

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
// PS5: save states. The numbers in the guest's code are places in this table, and it fills in the order in which the
// titles of this run asked for their functions. A state keeps the functions as distances from this one: only the same
// build has the same.
uint64 PPCInterpreter_ps5FunctionToOffset(HLECALL function)
{
	return (uint64)((uintptr_t)function - (uintptr_t)&PPCInterpreter_virtualHLE);
}

HLECALL PPCInterpreter_ps5FunctionFromOffset(uint64 offset)
{
	return (HLECALL)((uintptr_t)&PPCInterpreter_virtualHLE + (uintptr_t)offset);
}

std::vector<uint64> PPCInterpreter_ps5GetHleTable()
{
	std::unique_lock _l(s_ppcHleTableMutex);
	std::vector<uint64> table;
	for (sint32 i = 0; i < s_ppcHleTableWriteIndex; i++)
		table.push_back(PPCInterpreter_ps5FunctionToOffset(s_ppcHleTable[i]));
	return table;
}

// The state's functions at the state's numbers, and those only this run has behind them. Where each number of before is
// now; empty when none has changed.
std::vector<HLEIDX> PPCInterpreter_ps5SetHleTable(const std::vector<uint64>& saved)
{
	std::unique_lock _l(s_ppcHleTableMutex);
	const std::vector<HLECALL> before(s_ppcHleTable, s_ppcHleTable + s_ppcHleTableWriteIndex);
	std::unordered_map<HLECALL, HLEIDX> numbers;
	s_ppcHleTableWriteIndex = 0;
	const auto add = [&](HLECALL function) {
		if (numbers.emplace(function, s_ppcHleTableWriteIndex).second)
		{
			cemu_assert(s_ppcHleTableWriteIndex < HLE_TABLE_CAPACITY);
			s_ppcHleTable[s_ppcHleTableWriteIndex++] = function;
		}
	};
	for (const uint64 offset : saved)
		add(PPCInterpreter_ps5FunctionFromOffset(offset));
	for (HLECALL function : before)
		add(function);
	std::vector<HLEIDX> newNumbers;
	bool changed = false;
	for (size_t i = 0; i < before.size(); i++)
	{
		newNumbers.push_back(numbers.at(before[i]));
		changed |= newNumbers.back() != (HLEIDX)i;
	}
	if (!changed)
		newNumbers.clear();
	return newNumbers;
}
#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the last library calls of each core, for the crash report (diag/GuestCrash.cpp). A core's ring is
// written by its own host thread, but for the result of a call whose guest thread moved to another core;
// no lock is taken, and a result in the wrong place costs a wrong line in a report.
PS5LibCallRing g_ps5LibCalls[3];

// back 0: the newest. false: there are no more.
bool PPCInterpreter_ps5GetLibCall(uint32 core, uint32 back, PS5LibCall& call)
{
	if (core >= 3 || back >= kPS5LibCallCount || back >= g_ps5LibCalls[core].next)
		return false;
	call = g_ps5LibCalls[core].calls[(g_ps5LibCalls[core].next - 1 - back) % kPS5LibCallCount];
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
