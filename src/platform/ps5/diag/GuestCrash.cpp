// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the guest's part of the crash report (GuestCrash.h).
//
// Upstream Cemu writes the same facts after a crash on the PC: ExceptionHandler_LogGeneralInfo
// (src/Common/ExceptionHandler/ExceptionHandler.cpp) prints "IP .. LR .. Thread ..", the 32 general
// registers, a PPC stack trace (DebugLogStackTrace, src/Cafe/OS/libs/coreinit/coreinit.cpp) and the
// list of PPC threads. It does so through fmt, cemuLog's file and its mutex, and a mutex-held symbol
// lookup, which a signal handler on the console cannot risk: a fault while another thread holds the
// log's lock would never end, and the console only closes the title. This file keeps upstream's
// layout and its sources of truth (PPCInterpreter_getCurrentInstance, coreinit::OSGetCurrentThread,
// OSThread_t's stack limits, memory_isAddressRangeAccessible, RPLLoader_FindModuleByCodeAddr,
// coreinit::OSTryLockActiveThreadList) and adds what upstream cannot say: the guest address of the
// fault, the module and offset of IP and LR, and whether the host was in recompiled code
// (PPCRecompiler_ps5FindFunctionByHostAddress). Formatting is snprintf into the stack; every guest
// read is checked against Cemu's mapped ranges first; the locks are only tried.

#include "diag/GuestCrash.h"

#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/OS/RPL/rpl_structs.h"
#include "Cafe/OS/RPL/rpl_symbol_storage.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

std::vector<std::string> fsc_ps5RecentFiles(); // src/Cafe/Filesystem/fsc.cpp
bool fsc_ps5TryRecentFiles(void (*each)(const char* line));

namespace
{
	ps5::crash::LineWriter s_write = nullptr;

	void Out(const char* format, ...) __attribute__((format(printf, 1, 2)));
	void Out(const char* format, ...)
	{
		char text[256];
		std::memcpy(text, "  guest: ", 9);
		va_list args;
		va_start(args, format);
		int length = std::vsnprintf(text + 9, sizeof(text) - 10, format, args);
		va_end(args);
		if (length < 0)
			return;
		length += 9;
		if (length > static_cast<int>(sizeof(text)) - 1)
			length = static_cast<int>(sizeof(text)) - 1;
		text[length++] = '\n';
		s_write(text, static_cast<size_t>(length));
	}

	bool Readable(uint32 address, uint32 size)
	{
		return memory_base != nullptr && memory_isAddressRangeAccessible(address, size);
	}

	// "red-pro2 + 0x1a4 (file address 0x020001a4)", the MMU range's name, or that nothing is mapped there
	void Where(uint32 address, char* out, size_t size)
	{
		if (const RPLModule* module = RPLLoader_FindModuleByCodeAddr(address))
		{
			const uint32 offset = address - module->regionMappingBase_text.GetMPTR();
			std::snprintf(out, size, "%s + 0x%x (file address 0x%08x)", module->moduleName.c_str(), offset,
						  module->regionOrigAddr_text + offset);
			return;
		}
		if (const MMURange* range = memory_getMMURangeByAddress(address))
		{
			const std::string_view name = range->getName();
			std::snprintf(out, size, "%.*s + 0x%x%s", static_cast<int>(name.size()), name.data(), address - range->getBase(),
						  range->isMapped() ? "" : ", not mapped");
			return;
		}
		if (address < 0x00010000)
			std::snprintf(out, size, "no guest memory: Cemu maps nothing below 0x00010000 (a null pointer's field)");
		else
			std::snprintf(out, size, "no guest memory: in none of Cemu's MMU ranges");
	}

	// The guest thread's name, read byte by byte from guest memory.
	void ThreadName(const OSThread_t* thread, char* out, size_t size)
	{
		std::snprintf(out, size, "(no name)");
		const MPTR name = thread->threadName.GetMPTR();
		if (name == MPTR_NULL)
			return;
		size_t n = 0;
		for (; n + 1 < size && n < 47; n++)
		{
			if (!Readable(name + static_cast<uint32>(n), 1))
				break;
			const char c = static_cast<char>(memory_readU8(name + static_cast<uint32>(n)));
			if (c == '\0')
				break;
			out[n] = (c >= 0x20 && c < 0x7f) ? c : '?';
		}
		out[n] = '\0';
		if (n == 0)
			std::snprintf(out, size, "(no name)");
	}

	const OSThread_t* GuestThread(const OSThread_t* thread)
	{
		if (!thread || !memory_base)
			return nullptr;
		const uintptr_t host = reinterpret_cast<uintptr_t>(thread);
		const uintptr_t base = reinterpret_cast<uintptr_t>(memory_base);
		if (host < base || host - base >= 0x100000000ull)
			return nullptr;
		return Readable(static_cast<uint32>(host - base), sizeof(OSThread_t)) ? thread : nullptr;
	}

	void Backchain(uint32 sp, const OSThread_t* thread, int most = 16)
	{
		uint32 stackMin = 0, stackMax = 0xffffffff;
		if (thread)
		{
			stackMin = thread->stackEnd.GetMPTR();
			stackMax = thread->stackBase.GetMPTR();
		}
		Out("backchain from r1 0x%08x (each frame's saved LR):", sp);
		int depth = 0;
		for (; depth < most; depth++)
		{
			if ((sp & 3) != 0 || !Readable(sp, 4))
				break;
			const uint32 next = memory_readU32(sp);
			if (next <= sp || (next & 3) != 0 || next < stackMin || next > stackMax || !Readable(next, 8))
				break;
			const uint32 returnAddress = memory_readU32(next + 4);
			char where[160];
			Where(returnAddress, where, sizeof(where));
			Out("  #%-2d sp 0x%08x lr 0x%08x  %s", depth, next, returnAddress, where);
			sp = next;
		}
		if (depth == 0)
			Out("  (no frame: r1 is not in the thread's stack or the chain ends at once)");
	}

	// Guest memory, eight words a line, up to the first word that is not mapped.
	void Words(const char* what, uint32 address, uint32 count)
	{
		address &= ~3u;
		for (uint32 done = 0; done < count; done += 8)
		{
			char line[8 * 9 + 1];
			int n = 0;
			for (uint32 i = done; i < count && i < done + 8 && Readable(address + i * 4, 4); i++)
				n += std::snprintf(line + n, sizeof(line) - n, " %08x", memory_readU32(address + i * 4));
			if (n == 0)
				return;
			Out("  %s %08x:%s", what, address + done * 4, line);
		}
	}

	// The instructions before and at IP, and before each of the first return addresses: enough to see
	// which load gave the address that faulted.
	// In recompiled code IP is where the block was entered from: the function that ran is written too.
	void Code(uint32 ip, uint32 lr, uint32 sp, uint32 recompiledAddress, uint32 recompiledSize)
	{
		Out("the title's instructions:");
		if (recompiledSize != 0)
			Words("fn ", recompiledAddress, std::min<uint32>(recompiledSize / 4, 128));
		Words("IP ", ip - 40 * 4, 48);
		if (lr < ip - 40 * 4 || lr > ip + 8 * 4)
			Words("LR ", lr - 24 * 4, 32);
		for (int depth = 0; depth < 3; depth++)
		{
			if ((sp & 3) != 0 || !Readable(sp, 4))
				return;
			const uint32 next = memory_readU32(sp);
			if (next <= sp || (next & 3) != 0 || !Readable(next, 8))
				return;
			Words("ret", memory_readU32(next + 4) - 24 * 4, 32);
			sp = next;
		}
	}

	// What the registers that hold addresses of data point at, and the stack from r1.
	void Data(const uint32* gprs)
	{
		Out("the title's data:");
		Words("r1 ", gprs[1], 32);
		for (int r = 3; r < 32; r++)
		{
			const uint32 address = gprs[r];
			if (address < 0x10000000 || (r > 12 && r < 24))
				continue; // code or a number; r13 to r23 seldom hold what the function works on
			bool shown = false;
			for (int before = 3; before < r && !shown; before++)
				shown = gprs[before] == address && !(before > 12 && before < 24);
			char name[8];
			std::snprintf(name, sizeof(name), "r%-2d", r);
			if (!shown)
				Words(name, address, 16);
		}
	}

	// The thread's own library calls (its stack holds the caller's r1), the newest first.
	void LibraryCalls(uint32 core, const OSThread_t* thread)
	{
		Out("the last library calls of this thread, the newest first:");
		int shown = 0;
		unsigned again = 0; // the same function called from the same place: only its last call is written
		uint32 lastAddress = 0, lastLr = 0;
		PS5LibCall call;
		for (uint32 back = 0; shown < 24 && PPCInterpreter_ps5GetLibCall(core, back, call); back++)
		{
			if (thread && (call.r1 < thread->stackEnd.GetMPTR() || call.r1 > thread->stackBase.GetMPTR()))
				continue;
			if (shown != 0 && call.address == lastAddress && call.lr == lastLr)
			{
				again++;
				continue;
			}
			if (again != 0)
				Out("    and %u more from there before it", again);
			again = 0;
			lastAddress = call.address;
			lastLr = call.lr;
			shown++;
			const RPLStoredSymbol* function = rplSymbolStorage_ps5TryGetByAddress(call.address);
			char result[24] = "did not return";
			if (call.returned)
				std::snprintf(result, sizeof(result), "= %08x", call.result);
			Out("  %08x %s.%s(%08x, %08x, %08x) %s, from %08x", call.address, function ? static_cast<const char*>(function->libName) : "?",
				function ? static_cast<const char*>(function->symbolName) : "?", call.r3, call.r4, call.r5, result, call.lr);
		}
		if (again != 0)
			Out("    and %u more from there before it", again);
		if (shown == 0)
			Out("  (none)");
	}

	// Upstream's "PPC threads" list (ExceptionHandler_LogGeneralInfo), one line each, the lock only tried.
	void Threads()
	{
		std::span<OSThread_t*> threads;
		if (!coreinit::OSTryLockActiveThreadList(threads))
		{
			Out("PPC threads: the list is locked by another thread, not read");
			return;
		}
		Out("PPC threads (%u):", static_cast<unsigned>(threads.size()));
		unsigned shown = 0;
		for (OSThread_t* thread : threads)
		{
			if (shown++ == 32)
			{
				Out("  ... %u more", static_cast<unsigned>(threads.size()) - 32);
				break;
			}
			if (!GuestThread(thread))
				continue;
			const OSThread_t::THREAD_STATE state = thread->state;
			const char* stateName = "UNDEFINED";
			if (thread->suspendCounter != 0)
				stateName = "SUSPENDED";
			else if (state == OSThread_t::THREAD_STATE::STATE_NONE)
				stateName = "NONE";
			else if (state == OSThread_t::THREAD_STATE::STATE_READY)
				stateName = "READY";
			else if (state == OSThread_t::THREAD_STATE::STATE_RUNNING)
				stateName = "RUNNING";
			else if (state == OSThread_t::THREAD_STATE::STATE_WAITING)
				stateName = "WAITING";
			else if (state == OSThread_t::THREAD_STATE::STATE_MORIBUND)
				stateName = "MORIBUND";
			const uint8 affinity = thread->attr;
			char name[48];
			ThreadName(thread, name, sizeof(name));
			Out("  %08x Ent %08x IP %08x LR %08x %-9s Aff %d%d%d Pri %2d Name %s", MEMPTR<OSThread_t>(thread).GetMPTR(),
				thread->entrypoint.GetMPTR(), thread->context.srr0, _swapEndianU32(thread->context.lr), stateName, (affinity >> 0) & 1,
				(affinity >> 1) & 1, (affinity >> 2) & 1, static_cast<int>(thread->effectivePriority), name);
		}
		coreinit::OSUnlockActiveThreadList();
	}
}

namespace ps5::crash
{
	void ReportGuest(const HostFault& fault, LineWriter write)
	{
		if (!write)
			return;
		s_write = write;

		// the guest address of the fault, when it is in the 4 GiB of guest memory
		const uintptr_t base = reinterpret_cast<uintptr_t>(memory_base);
		const bool inGuest = fault.hasFaultAddress && base != 0 && fault.faultAddress >= base && fault.faultAddress - base < 0x100000000ull;
		char where[160];
		PPCInterpreter_t* const hCPU = PPCInterpreter_getCurrentInstance();
		if (!hCPU)
		{
			if (inGuest)
			{
				const uint32 address = static_cast<uint32>(fault.faultAddress - base);
				Where(address, where, sizeof(where));
				Out("guest address 0x%08x faulted (memory base 0x%llx): %s; this thread runs no PPC core (host code reading guest memory)",
					address, static_cast<unsigned long long>(base), where);
			}
			else
				Out("none: this thread runs no PPC core and the fault is not in guest memory");
			return;
		}

		const OSThread_t* const thread = GuestThread(coreinit::OSGetCurrentThread());
		const uint32 threadAddress = thread ? MEMPTR<OSThread_t>(const_cast<OSThread_t*>(thread)).GetMPTR() : 0;
		if (thread)
		{
			char name[48];
			ThreadName(thread, name, sizeof(name));
			Out("PPC core %u, thread 0x%08x \"%s\", stack 0x%08x..0x%08x", hCPU->spr.UPIR, threadAddress, name,
				thread->stackEnd.GetMPTR(), thread->stackBase.GetMPTR());
		}
		else
			Out("PPC core %u, no current OSThread", hCPU->spr.UPIR);

		if (inGuest)
		{
			const uint32 address = static_cast<uint32>(fault.faultAddress - base);
			Where(address, where, sizeof(where));
			Out("the fault is at guest address 0x%08x (memory base 0x%llx): %s", address, static_cast<unsigned long long>(base), where);
		}
		else if (fault.hasFaultAddress)
			Out("the fault address 0x%llx is not guest memory (memory base 0x%llx)", static_cast<unsigned long long>(fault.faultAddress),
				static_cast<unsigned long long>(base));

		// which host code: recompiled guest code, or Cemu's own (the interpreter, an HLE function)
		uint32 funcAddress = 0, funcSize = 0;
		uintptr_t hostCode = 0;
		size_t hostSize = 0;
		const int found = fault.rip ? PPCRecompiler_ps5FindFunctionByHostAddress(fault.rip, &funcAddress, &funcSize, &hostCode, &hostSize) : 0;
		const bool recompiled = found == 1;
		if (recompiled)
		{
			Where(funcAddress, where, sizeof(where));
			Out("the host was in recompiled code: guest function 0x%08x..0x%08x = %s; host code 0x%llx + 0x%llx", funcAddress,
				funcAddress + funcSize, where, static_cast<unsigned long long>(hostCode),
				static_cast<unsigned long long>(fault.rip - hostCode));
			Out("the recompiler keeps the guest registers in host registers: IP, LR and the registers below are as last stored, "
				"the faulting instruction is within the function above");
		}
		else if (found == 0)
			Out("the host was not in recompiled code: Cemu's interpreter (IP is the faulting instruction) or an HLE function");
		else if (found == -2)
			Out("the recompiler is off (interpreter mode): Cemu's interpreter (IP is the faulting instruction) or an HLE function");
		else
			Out("the host code was not looked up: the recompiler's lock is held");

		Out("IP 0x%08x LR 0x%08x Thread 0x%08x", hCPU->instructionPointer, hCPU->spr.LR, threadAddress);
		Where(hCPU->instructionPointer, where, sizeof(where));
		Out("IP = %s", where);
		Where(hCPU->spr.LR, where, sizeof(where));
		Out("LR = %s", where);
		const uint32* const gprs = hCPU->gpr;
		Out("r0 =%08x r1 =%08x r2 =%08x r3 =%08x r4 =%08x r5 =%08x r6 =%08x r7 =%08x", gprs[0], gprs[1], gprs[2], gprs[3], gprs[4],
			gprs[5], gprs[6], gprs[7]);
		Out("r8 =%08x r9 =%08x r10=%08x r11=%08x r12=%08x r13=%08x r14=%08x r15=%08x", gprs[8], gprs[9], gprs[10], gprs[11], gprs[12],
			gprs[13], gprs[14], gprs[15]);
		Out("r16=%08x r17=%08x r18=%08x r19=%08x r20=%08x r21=%08x r22=%08x r23=%08x", gprs[16], gprs[17], gprs[18], gprs[19],
			gprs[20], gprs[21], gprs[22], gprs[23]);
		Out("r24=%08x r25=%08x r26=%08x r27=%08x r28=%08x r29=%08x r30=%08x r31=%08x", gprs[24], gprs[25], gprs[26], gprs[27],
			gprs[28], gprs[29], gprs[30], gprs[31]);
		Out("CTR 0x%08x", hCPU->spr.CTR);
		Backchain(gprs[1], thread);
		Code(hCPU->instructionPointer, hCPU->spr.LR, gprs[1], funcAddress, recompiled ? funcSize : 0);
		Data(gprs);
		LibraryCalls(hCPU->spr.UPIR, thread);
		Threads();
		Out("the last files, the oldest first:");
		if (!fsc_ps5TryRecentFiles([](const char* line) { Out("  %s", line); }))
			Out("  not read: another thread is opening one");
	}

	void ReportWaiting(LineWriter write)
	{
		if (!write)
			return;
		s_write = write;
		Threads();
		std::span<OSThread_t*> threads;
		if (coreinit::OSTryLockActiveThreadList(threads))
		{
			int shown = 0;
			for (OSThread_t* thread : threads)
			{
				if (!GuestThread(thread) || thread->state != OSThread_t::THREAD_STATE::STATE_WAITING || thread->suspendCounter != 0)
					continue;
				char name[48];
				ThreadName(thread, name, sizeof(name));
				if (std::strncmp(name, "{SYS", 4) == 0)
					continue; // coreinit's own
				if (++shown > 24)
					break;
				const RPLStoredSymbol* function = rplSymbolStorage_getByAddress(thread->context.srr0);
				char where[160];
				Where(thread->context.srr0, where, sizeof(where));
				Out("%08x \"%s\" waits in %s%s%s; mutex %08x, queue %08x", MEMPTR<OSThread_t>(thread).GetMPTR(), name,
					function ? static_cast<const char*>(function->libName) : where, function ? "." : "",
					function ? static_cast<const char*>(function->symbolName) : "", thread->waitingForMutex.GetMPTR(), thread->currentWaitQueue.GetMPTR());
				Backchain(_swapEndianU32(thread->context.gpr[1]), thread, 8);
			}
			coreinit::OSUnlockActiveThreadList();
		}
		const std::vector<std::string> files = fsc_ps5RecentFiles();
		Out("the last %u files:", static_cast<unsigned>(files.size()));
		for (const std::string& file : files)
			Out("  %s", file.c_str());
	}
}
