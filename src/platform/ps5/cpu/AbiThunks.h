// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the recompiler's calls to the host, from the Microsoft x64 convention to the System V one.
//
// Cemu's x64 recompiler (src/Cafe/HW/Espresso/Recompiler/BackendX64) emits code that calls host functions the Microsoft
// way. On Linux and macOS those functions are __attribute__((ms_abi)) (ATTR_MS_ABI, Common/precompiled.h); the console's
// compiler (x86_64-sie-ps5) has no such attribute, so there they are System V functions. BackendX64.cpp (its "PS5:" hunks)
// asks CemuPS5_AbiThunk for the address to call in place of each host function, where it emits a call to the host
// (call_imm and MACRO_HLE): a host call Cemu adds later goes through a thunk too (ps5/docs/FEASIBILITY.md 2.2, RISKS R06).
//
// What a thunk has to make up for:
//   arguments   RCX, RDX, R8, R9 there, RDI, RSI, RDX, RCX here; the first four floating point ones are in XMM0-XMM3 in both
//   kept        the generated code expects RDI, RSI and XMM6-XMM15 back as they were, a System V function may change them
//   the stack   call_imm can arrive with a stack that isn't 16-byte aligned
// Arguments are moved by their position, which is right while a target takes integers only, or floating point only, and at
// most four: all of the recompiler's do. The way in (the host entering generated code) needs none: the generated entry takes its
// arguments from RDI and RSI (BackendX64.cpp, PS5: hunk) and keeps the registers of both conventions.
//
// A thunk is a copy of a piece of code written once in assembly (AbiThunks.cpp) with the target's address put in. The copies
// are in 64 KiB blocks of executable memory, one for each host function there is, and stay for the process's life.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::cpu
{
	constexpr size_t kAbiThunkSize = 256;		 // the room of one, a multiple of 16
	constexpr size_t kAbiThunkChunk = 64 * 1024; // of executable memory, taken at once

	// Writes the thunk for `target` to out, which has room for kAbiThunkSize bytes; all of them are written.
	size_t EncodeMsToSysvThunk(uint8_t* out, uintptr_t target);

	// Where the blocks come from (they must be readable, writable and executable). Without one it is Cemu's MemMapper; the
	// host tests have their own.
	using ExecAllocator = void* (*)(size_t bytes);
	void SetAbiThunkAllocator(ExecAllocator allocator);

	// The address that calls `target`: made when first asked for, the same one ever after. 0: no executable memory.
	uintptr_t MsToSysvThunk(uintptr_t target);

	struct AbiThunkStats
	{
		uint32_t thunks;	// host functions that have one
		uint32_t chunks;	// blocks of executable memory
		uint64_t execBytes; // their size
		uint64_t lookups;	// how often the recompiler asked
	};
	AbiThunkStats GetAbiThunkStats();
}

// For BackendX64.cpp's PS5: hunks, which declare it themselves: MsToSysvThunk, or the end of the title with a line in the
// log when there is no executable memory left.
uint64_t CemuPS5_AbiThunk(uint64_t target);
