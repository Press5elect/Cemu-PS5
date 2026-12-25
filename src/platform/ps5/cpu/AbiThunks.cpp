// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the recompiler's calls to the host, from the Microsoft x64 convention to the System V one. See AbiThunks.h.
//
// Built into the title, into Cemu's core for the PC's pc-ps5abi preset (CEMU_PS5_ABI_ON_HOST, src/Cafe/CMakeLists.txt), and
// alone for ps5/tests/thunk_test.cpp (CEMU_ABI_THUNKS_STANDALONE: without Cemu's headers).

#include "AbiThunks.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#if !defined(CEMU_ABI_THUNKS_STANDALONE)
#include "Common/precompiled.h"
#include "util/MemMapper/MemMapper.h"
#endif

// The code every thunk is a copy of. It is data here, never run in place: the console's program code can't be read. It
// must not refer to anything by its own position. RBP keeps the stack as it came; the two pushes under it are what
// RSI and RDI were.
asm(R"(
	.pushsection .rodata.cemups5_hostcall, "a", @progbits
	.p2align 4
	.globl CemuPS5_HostCallCode, CemuPS5_HostCallTarget, CemuPS5_HostCallCodeEnd
	.hidden CemuPS5_HostCallCode, CemuPS5_HostCallTarget, CemuPS5_HostCallCodeEnd
CemuPS5_HostCallCode:
	pushq	%rbp
	movq	%rsp, %rbp
	pushq	%rsi
	pushq	%rdi
	subq	$160, %rsp
	andq	$-16, %rsp
	movaps	%xmm6, (%rsp)
	movaps	%xmm7, 16(%rsp)
	movaps	%xmm8, 32(%rsp)
	movaps	%xmm9, 48(%rsp)
	movaps	%xmm10, 64(%rsp)
	movaps	%xmm11, 80(%rsp)
	movaps	%xmm12, 96(%rsp)
	movaps	%xmm13, 112(%rsp)
	movaps	%xmm14, 128(%rsp)
	movaps	%xmm15, 144(%rsp)
	movq	%rcx, %rdi
	movq	%rdx, %rsi
	movq	%r8, %rdx
	movq	%r9, %rcx
	.byte	0x48, 0xb8			# movabsq $target, %rax
CemuPS5_HostCallTarget:
	.quad	0
	callq	*%rax
	movaps	(%rsp), %xmm6
	movaps	16(%rsp), %xmm7
	movaps	32(%rsp), %xmm8
	movaps	48(%rsp), %xmm9
	movaps	64(%rsp), %xmm10
	movaps	80(%rsp), %xmm11
	movaps	96(%rsp), %xmm12
	movaps	112(%rsp), %xmm13
	movaps	128(%rsp), %xmm14
	movaps	144(%rsp), %xmm15
	movq	-8(%rbp), %rsi
	movq	-16(%rbp), %rdi
	leaveq
	retq
CemuPS5_HostCallCodeEnd:
	.popsection
)");

extern "C" const uint8_t CemuPS5_HostCallCode[], CemuPS5_HostCallTarget[], CemuPS5_HostCallCodeEnd[];

namespace ps5::cpu
{
	namespace
	{
		constexpr uint8_t kInt3 = 0xcc;

		void* TakeExecutable(size_t bytes)
		{
#if defined(CEMU_ABI_THUNKS_STANDALONE)
			(void)bytes;
			return nullptr;
#else
			return MemMapper::AllocateMemory(nullptr, bytes, MemMapper::PAGE_PERMISSION::P_RWX);
#endif
		}

		struct Thunks
		{
			std::mutex mutex;
			ExecAllocator allocate = TakeExecutable;
			std::unordered_map<uintptr_t, uintptr_t> byTarget;
			uint8_t* next = nullptr; // where the next one goes in the block that is being filled
			uint8_t* end = nullptr;	 // that block's end
			AbiThunkStats stats{};
		};

		Thunks& All() // made when first used: the recompiler can start before this file's statics are there
		{
			static Thunks thunks;
			return thunks;
		}
	}

	size_t EncodeMsToSysvThunk(uint8_t* out, uintptr_t target)
	{
		const size_t length = CemuPS5_HostCallCodeEnd - CemuPS5_HostCallCode;
		if (length > kAbiThunkSize)
			std::abort();
		std::memcpy(out, CemuPS5_HostCallCode, length);
		std::memcpy(out + (CemuPS5_HostCallTarget - CemuPS5_HostCallCode), &target, sizeof(target));
		std::fill(out + length, out + kAbiThunkSize, kInt3);
		return kAbiThunkSize;
	}

	void SetAbiThunkAllocator(ExecAllocator allocator)
	{
		Thunks& all = All();
		std::lock_guard lock(all.mutex);
		all.allocate = allocator ? allocator : TakeExecutable;
	}

	uintptr_t MsToSysvThunk(uintptr_t target)
	{
		Thunks& all = All();
		std::lock_guard lock(all.mutex);
		++all.stats.lookups;
		const auto known = all.byTarget.find(target);
		if (known != all.byTarget.end())
			return known->second;

		if (all.next == all.end)
		{
			auto* const block = static_cast<uint8_t*>(all.allocate(kAbiThunkChunk));
			if (!block)
				return 0;
			all.next = block;
			all.end = block + kAbiThunkChunk;
			++all.stats.chunks;
			all.stats.execBytes += kAbiThunkChunk;
		}
		// No thread can be in these bytes: the code that will call them is still being emitted.
		EncodeMsToSysvThunk(all.next, target);
		const auto address = reinterpret_cast<uintptr_t>(all.next);
		all.next += kAbiThunkSize;
		++all.stats.thunks;
		all.byTarget[target] = address;
		return address;
	}

	AbiThunkStats GetAbiThunkStats()
	{
		Thunks& all = All();
		std::lock_guard lock(all.mutex);
		return all.stats;
	}
}

uint64_t CemuPS5_AbiThunk(uint64_t target)
{
	if (const uintptr_t thunk = ps5::cpu::MsToSysvThunk(static_cast<uintptr_t>(target)))
		return thunk;
	std::fprintf(stderr, "abi thunks: no executable memory for the call to 0x%llx\n", static_cast<unsigned long long>(target));
#if !defined(CEMU_ABI_THUNKS_STANDALONE)
	cemuLog_log(LogType::Force, "PS5: no executable memory for the recompiler's calls to the host; stopping");
#endif
	std::abort();
}
