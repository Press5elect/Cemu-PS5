// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 BlackBearReloaded (ps5-native-app-boilerplate's tooling/native/app_crt.cpp, as
//   PS5_Vulkan carries it)
// Copyright (C) 2026 Press5elect and the PSFlyCast contributors (the BSS clear, shell/ps5/runtime/ps5_crt.cpp)
// Copyright (C) 2026 Press5elect (the changes for Cemu-PS5)
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the title's process start (_start), linked in place of PS5_Vulkan's app_crt.cpp.
//
//   1. The BSS is cleared before anything reads it: the console's loader was found not to zero it
//      (PS5 RetroArch's signal counter, PSFlyCast's ps5_crt.cpp). Only words that are not zero are
//      written, so the BSS's untouched pages are not all committed by the clear; the count of
//      non-zero bytes found is kept for the boot log (evidence of what the loader does).
//   2. MXCSR: the console starts a title at 0x9fe0 (FTZ and DAZ on: ps5-homebrew platform
//      contracts, "Floating-point state"). The value found is kept for the boot log, then
//      ps5_fp_ieee() (ps5platform/fp.h) sets 0x1f80 before any constructor runs. Threads inherit
//      their creator's MXCSR through the platform layer's pthread_create wrap (its src/threads.c),
//      which PS5_Vulkan's link recipe binds (--wrap=pthread_create): sys/threads.cpp checks it.
//   3. Constructors, main, then catchReturnFromMain (frontend/App.cpp), which asks the shell to
//      close the title and never returns. exit() is not reached.

#include <cstddef>
#include <cstdint>

#include "sys/crt.h"

using Destructor = void (*)();
using Initializer = void (*)();

extern "C"
{
	void _init_env(void* process_parameters);
	void ps5_fp_ieee(void); // ps5platform/fp.h
	int atexit(Destructor callback);
	[[noreturn]] void exit(int status);
	int application_main(int argc, char** argv, char** envp) __asm__("main");
	void catchReturnFromMain(int status); // frontend/App.cpp

	extern Initializer __preinit_array_start[] __attribute__((weak));
	extern Initializer __preinit_array_end[] __attribute__((weak));
	extern Initializer __init_array_start[] __attribute__((weak));
	extern Initializer __init_array_end[] __attribute__((weak));
	extern Initializer __fini_array_start[] __attribute__((weak));
	extern Initializer __fini_array_end[] __attribute__((weak));

	// ps5/link/cemu-title.ld
	extern char __bss_start[] __attribute__((weak));
	extern char __bss_end[] __attribute__((weak));
}

// In .data, not the BSS they describe (written after the clear in any case).
__attribute__((section(".data"))) uint32_t g_ps5_crt_mxcsr_at_start = 0;
__attribute__((section(".data"))) uint64_t g_ps5_crt_bss_bytes = 0;
__attribute__((section(".data"))) uint64_t g_ps5_crt_bss_dirty_bytes = 0;

namespace
{
	void run_forward(Initializer* first, Initializer* last) noexcept
	{
		if (first == nullptr || last == nullptr)
			return;
		while (first != last)
			(*first++)();
	}

	void run_reverse(Initializer* first, Initializer* last) noexcept
	{
		if (first == nullptr || last == nullptr)
			return;
		while (last != first)
			(*--last)();
	}

	// Plain loops the compiler may not turn into library calls: nothing has run yet.
	uint64_t clear_bss() noexcept
	{
		if (__bss_start == nullptr || __bss_end == nullptr || +__bss_end <= +__bss_start)
			return 0;
		uint64_t dirty = 0;
		volatile char* at = __bss_start;
		volatile char* const end = __bss_end;
		while (at != end && (reinterpret_cast<uintptr_t>(at) & 7) != 0)
		{
			if (*at != 0) { *at = 0; dirty++; }
			at++;
		}
		for (; end - at >= 8; at += 8)
		{
			volatile uint64_t* const word = reinterpret_cast<volatile uint64_t*>(at);
			if (*word != 0) { *word = 0; dirty += 8; }
		}
		for (; at != end; at++)
			if (*at != 0) { *at = 0; dirty++; }
		return dirty;
	}
}

extern "C" void _init()
{
	run_forward(__preinit_array_start, __preinit_array_end);
	run_forward(__init_array_start, __init_array_end);
}

extern "C" void _fini()
{
	run_reverse(__fini_array_start, __fini_array_end);
}

extern "C" [[noreturn]] __attribute__((visibility("default"))) void
_start(void* process_parameters, Destructor loader_teardown)
{
	const uint64_t dirty = clear_bss();
	g_ps5_crt_bss_dirty_bytes = dirty;
	g_ps5_crt_bss_bytes = (__bss_start && __bss_end) ? static_cast<uint64_t>(__bss_end - __bss_start) : 0;

	uint32_t mxcsr;
	__asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
	g_ps5_crt_mxcsr_at_start = mxcsr;

	const int argc = *static_cast<const int*>(process_parameters);
	auto* parameters = static_cast<std::uint8_t*>(process_parameters);
	auto** argv = reinterpret_cast<char**>(parameters + sizeof(std::uint64_t));

	ps5_fp_ieee();
	_init_env(process_parameters);
	if (loader_teardown != nullptr)
		(void)atexit(loader_teardown);
	(void)atexit(_fini);
	_init();
	const int status = application_main(argc, argv, nullptr);
	catchReturnFromMain(status); // asks the shell to close the title; does not return
	exit(status);
}
