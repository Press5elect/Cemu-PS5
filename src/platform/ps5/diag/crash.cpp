// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the crash report, after Crux2's ps5/frontend/ps5_crash.cpp.
//
// A title that faults is closed by the console with an error code and nothing else. This handler
// first writes what is needed into the boot log in the title folder (the signal, the fault address,
// the registers and the return addresses up the stack, by frame pointer: the title is built with
// -fno-omit-frame-pointer; on a guest core's thread also the emulated Wii U's state, diag/GuestCrash.cpp:
// the PPC thread, IP and LR with their module, the registers, the guest backchain, the guest address
// that faulted, the recompiled function the host was in), then hands the signal back to the console, which closes the title as
// it would have. Addresses are also given relative to the start of the program, so they can be
// looked up in the link's output whatever address the console loaded the title at:
//
//     ps5/tools/symbolize.sh 0x<offset>        (llvm-addr2line -f -C -e build/.../llvm-pie.elf)
//
// Also here: Cemu's ExceptionHandler_Init (Common/ExceptionHandler/ExceptionHandler.h), with the PS5
// handler behind it (ExceptionHandler_posix.cpp is not built for the PS5: its backtrace_symbols
// handler is replaced by this report in the boot log), and the
// --wrap of abort/exit/_exit/_Exit (ps5/tools/link-title.sh), so a title that ends without a signal
// still says who ended it. exit, _exit and _Exit then end the title the way main's return does
// (catchReturnFromMain): sceSystemServiceLoadExec("exit") and a wait, never the libc's exit. That
// would run atexit handlers and static destructors with threads still running (a joinable
// std::thread's destructor calls terminate, which writes a core dump to the internal NVMe), and
// the system call behind it is refused on the console (SIGSYS). abort stays the libc's: its
// SIGABRT goes through the crash report.

#include "cpu/ThreadLayout.h"
#include "diag/bootlog.h"
#include "diag/crash.h"
#include "diag/GuestCrash.h"
#include "diag/Profiler.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <pthread.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

// Refuses to build against an SDK whose ucontext_t is not the console's layout (platform layer).
#include <ps5platform/context.h>
#include <ps5platform/klog.h>

// libkernel and SceSystemService; declared as PS5_VulkanTemplate's ps5/src/platform.c and Crux2
// declare them (no SDK header).
extern "C" int sceKernelUsleep(unsigned microseconds);
extern "C" int sceSystemServiceLoadExec(const char* path, const char* const* argv);

// The first byte of the program's image: ps5/link/cemu-title.ld places it at .text.
extern "C" const char __executable_start[] __attribute__((weak));

namespace
{
	std::atomic<uintptr_t> s_crashOwner{0};
	static_assert(std::atomic<uintptr_t>::is_always_lock_free, "the crash report's claim must not take a lock");

	const char* SignalName(int signal)
	{
		switch (signal)
		{
		case SIGSEGV: return "SIGSEGV (invalid memory access)";
		case SIGBUS: return "SIGBUS (bus error)";
		case SIGILL: return "SIGILL (illegal instruction)";
		case SIGFPE: return "SIGFPE (arithmetic error)";
		case SIGABRT: return "SIGABRT (abort)";
		case SIGTRAP: return "SIGTRAP (trap)";
		case SIGSYS: return "SIGSYS (bad system call)";
		default: return "signal";
		}
	}

	// Formatting on the stack and write(): nothing here allocates or takes a lock.
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
	void Line(const char* format, ...)
	{
		char text[256];
		va_list args;
		va_start(args, format);
		int length = std::vsnprintf(text, sizeof(text) - 1, format, args);
		va_end(args);
		if (length < 0)
			return;
		if (length > static_cast<int>(sizeof(text)) - 2)
			length = static_cast<int>(sizeof(text)) - 2;
		text[length++] = '\n';
		const int fd = ps5::bootlog::CrashFd();
		if (fd >= 0)
			(void)!write(fd, text, static_cast<size_t>(length));
		text[length] = '\0';
		(void)sceKernelDebugOutText(0, text);
	}

	// diag/GuestCrash.cpp's lines (each ending in '\n') into the boot log and the console's log, as Line does
	void RawLine(const char* text, size_t length)
	{
		const int fd = ps5::bootlog::CrashFd();
		if (fd >= 0)
			(void)!write(fd, text, length);
		char copy[256];
		const size_t n = std::min(length, sizeof(copy) - 1);
		std::memcpy(copy, text, n);
		copy[n] = '\0';
		(void)sceKernelDebugOutText(0, copy);
	}

	uintptr_t ProgramBase()
	{
		return reinterpret_cast<uintptr_t>(&__executable_start[0]);
	}

	void Address(const char* what, uintptr_t address)
	{
		const uintptr_t base = ProgramBase();
		if (base != 0 && address >= base && address - base < 0x40000000u)
			Line("  %-10s 0x%016llx  (program + 0x%llx)", what, static_cast<unsigned long long>(address),
				 static_cast<unsigned long long>(address - base));
		else
			Line("  %-10s 0x%016llx", what, static_cast<unsigned long long>(address));
	}

	void FrameWalk(uintptr_t frame, uintptr_t stack)
	{
		Line("  stack:");
		for (int depth = 0; depth < 32; depth++)
		{
			// A frame is above the stack pointer, within a thread's 2 MiB stack, and aligned.
			if (frame < stack || frame - stack > 0x200000 || (frame & 7) != 0)
				break;
			const uintptr_t* const words = reinterpret_cast<const uintptr_t*>(frame);
			const uintptr_t next = words[0];
			const uintptr_t returnAddress = words[1];
			if (returnAddress == 0)
				break;
			char label[16];
			std::snprintf(label, sizeof(label), "#%d", depth);
			Address(label, returnAddress);
			if (next <= frame)
				break;
			frame = next;
		}
	}

	void RestoreDefault(int signal)
	{
		struct sigaction sa;
		std::memset(&sa, 0, sizeof(sa));
		sigemptyset(&sa.sa_mask);
		sa.sa_handler = SIG_DFL;
		(void)sigaction(signal, &sa, nullptr);
	}

	// Back to the console. A fault re-executes with the default action; a trap or a refused system
	// call does not happen again by itself, so it is raised once more (Crux2).
	void HandBack(int signal)
	{
		RestoreDefault(signal);
		if (signal == SIGTRAP || signal == SIGSYS)
			(void)raise(signal);
	}

	void CrashSignalHandler(int signal, siginfo_t* info, void* ctx)
	{
		const uintptr_t self = reinterpret_cast<uintptr_t>(pthread_self());
		uintptr_t owner = 0;
		if (!s_crashOwner.compare_exchange_strong(owner, self, std::memory_order_acq_rel))
		{
			if (owner != self) // another thread's report is being written: let it finish (10 s at most)
				for (int waited = 0; waited < 100; waited++)
					sceKernelUsleep(100000);
			HandBack(signal);
			return;
		}

		const ucontext_t* const context = static_cast<const ucontext_t*>(ctx);
		Line("==== Cemu stopped: %s ====", SignalName(signal));
		Line("  signal %d, code %d, fault address 0x%016llx", signal, info ? info->si_code : 0,
			 static_cast<unsigned long long>(info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0));
		Address("program", ProgramBase());
		if (context)
		{
			const mcontext_t& mc = context->uc_mcontext;
			Address("rip", static_cast<uintptr_t>(mc.mc_rip));
			Line("  rsp 0x%016llx  rbp 0x%016llx  err 0x%llx", (unsigned long long)mc.mc_rsp,
				 (unsigned long long)mc.mc_rbp, (unsigned long long)mc.mc_err);
			Line("  rax 0x%016llx  rbx 0x%016llx  rcx 0x%016llx  rdx 0x%016llx", (unsigned long long)mc.mc_rax,
				 (unsigned long long)mc.mc_rbx, (unsigned long long)mc.mc_rcx, (unsigned long long)mc.mc_rdx);
			Line("  rsi 0x%016llx  rdi 0x%016llx  r8  0x%016llx  r9  0x%016llx", (unsigned long long)mc.mc_rsi,
				 (unsigned long long)mc.mc_rdi, (unsigned long long)mc.mc_r8, (unsigned long long)mc.mc_r9);
			Line("  r10 0x%016llx  r11 0x%016llx  r12 0x%016llx  r13 0x%016llx", (unsigned long long)mc.mc_r10,
				 (unsigned long long)mc.mc_r11, (unsigned long long)mc.mc_r12, (unsigned long long)mc.mc_r13);
			Line("  r14 0x%016llx  r15 0x%016llx", (unsigned long long)mc.mc_r14, (unsigned long long)mc.mc_r15);
			if (const int fd = ps5::bootlog::CrashFd(); fd >= 0)
				fsync(fd);
			FrameWalk(static_cast<uintptr_t>(mc.mc_rbp), static_cast<uintptr_t>(mc.mc_rsp));
			if (const int fd = ps5::bootlog::CrashFd(); fd >= 0)
				fsync(fd);
			// the emulated Wii U's side (the host's part is on the disk first, in case this faults)
			ps5::crash::HostFault fault;
			fault.hasFaultAddress = info && (signal == SIGSEGV || signal == SIGBUS);
			fault.faultAddress = info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
			fault.rip = static_cast<uintptr_t>(mc.mc_rip);
			ps5::crash::ReportGuest(fault, &RawLine);
		}
		Line("==== end of the report ====");
		if (const int fd = ps5::bootlog::CrashFd(); fd >= 0)
			fsync(fd);
		HandBack(signal);
	}

	void ReportEnding(const char* what, void* caller, const uintptr_t* frame)
	{
		Line("==== %s was called ====", what);
		Address("program", ProgramBase());
		Address("caller", reinterpret_cast<uintptr_t>(caller));
		FrameWalk(reinterpret_cast<uintptr_t>(frame), reinterpret_cast<uintptr_t>(frame));
		Line("==== end of the report ====");
		if (const int fd = ps5::bootlog::CrashFd(); fd >= 0)
			fsync(fd);
	}

	// Each thread that should report a stack overflow needs its own signal stack; the main
	// thread gets one at install time, and every thread that runs fibers (the guest cores) its own.
	// A thread's signal stack is turned off and freed when the thread ends (a key's destructor).
	constexpr size_t kSignalStackSize = 128 * 1024;
	pthread_key_t s_signalStackKey;
	pthread_once_t s_signalStackOnce = PTHREAD_ONCE_INIT;

	void FreeSignalStack(void* memory)
	{
		stack_t ss;
		std::memset(&ss, 0, sizeof(ss));
		ss.ss_flags = SS_DISABLE;
		if (sigaltstack(&ss, nullptr) == 0)
			std::free(memory);
		// else: still in use (the thread ends inside a handler); kept rather than freed under it.
	}

	void InstallSignalStack()
	{
		thread_local bool installed = false;
		if (installed)
			return;
		installed = true;
		(void)pthread_once(&s_signalStackOnce, [] { (void)pthread_key_create(&s_signalStackKey, FreeSignalStack); });
		void* memory = std::malloc(kSignalStackSize);
		if (!memory)
			return;
		stack_t ss;
		std::memset(&ss, 0, sizeof(ss));
		ss.ss_sp = memory;
		ss.ss_size = kSignalStackSize;
		if (sigaltstack(&ss, nullptr) != 0)
		{
			std::free(memory);
			return;
		}
		(void)pthread_setspecific(s_signalStackKey, memory);
	}

	// The end of exit/_exit/_Exit: as main's return (frontend/App.cpp catchReturnFromMain).
	[[noreturn]] void CloseTitle(bool flush)
	{
		if (flush)
			std::fflush(nullptr);
		Line("  asking the shell to close the title (sceSystemServiceLoadExec %d)", sceSystemServiceLoadExec("exit", nullptr));
		for (;;)
			sceKernelUsleep(100000);
	}
}

namespace ps5::crash
{
	void Install()
	{
		InstallSignalStack();
		for (const int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS})
		{
			struct sigaction sa;
			std::memset(&sa, 0, sizeof(sa));
			sigemptyset(&sa.sa_mask);
			sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
			sa.sa_sigaction = &CrashSignalHandler;
			(void)sigaction(signal, &sa, nullptr);
		}
		ps5::bootlog::Line("crash reporter: on (SIGSEGV SIGBUS SIGILL SIGFPE SIGABRT SIGTRAP SIGSYS; program at 0x%llx)",
						   static_cast<unsigned long long>(ProgramBase()));
	}

	void UseSignalStack()
	{
		InstallSignalStack();
	}

	[[noreturn]] void CrashNow()
	{
		ps5::bootlog::Line("testing: a deliberate crash (write to address 0x10)");
		*reinterpret_cast<volatile int*>(uintptr_t(0x10)) = 1;
		__builtin_trap();
	}
}

// ---- Cemu's ExceptionHandler API (Common/ExceptionHandler/ExceptionHandler.h) -------------------
// ExceptionHandler.cpp (CrashLog_*, built as upstream builds it) stays; this replaces
// ExceptionHandler_posix.cpp's ExceptionHandler_Init, which src/Common/CMakeLists.txt leaves out on PS5.

void ExceptionHandler_Init()
{
	ps5::crash::Install();
}

// ---- the driver's diagnostic hooks ----------------------------------------------------------------
// PS5_Mesa names both weakly (an undefined weak reference is null, and the driver then says nothing):
// ps5_title_breadcrumb at each step of RADV's start (radv_physical_device.c, the PS5 winsys), so the
// boot log's last line names the step a silent stop happened in; ps5_title_thread_named as each of
// the driver's own threads starts (the threaded recorder, radv_threaded_layer.c). As Crux2 defines them
// (ps5/frontend/ps5_platform.cpp, ps5_profiler.cpp).

extern "C" void ps5_title_breadcrumb(const char* text)
{
	ps5::bootlog::Line("radv: %s", text ? text : "");
	ps5::bootlog::Hurry(); // where a shader is, before the GPU runs it (PS5_Mesa 0035)
}

extern "C" void ps5_title_thread_named(const char* name)
{
	// A crash on the driver's thread is reported as one on the emulator's threads is.
	ps5::crash::UseSignalStack();
	ps5::bootlog::Line("driver thread started: %s", name ? name : "(unnamed)");
	ps5::cpu::PlaceNamedThread(name ? name : ""); // off the GPU thread's core, when that thread started it in a game
	if (name && (std::strcmp(name, "RADV recorder") == 0 || std::strcmp(name, "RADV submit") == 0))
		ps5::cpu::PlaceDriverThread(name);
	ps5::profiler::ThreadNamed(name);
}

// ---- abort/exit without a signal (--wrap in ps5/tools/link-title.sh) --------------------------

extern "C"
{
	[[noreturn]] void __real_abort(void);

	[[noreturn]] __attribute__((noinline)) void __wrap_abort(void)
	{
		ReportEnding("abort()", __builtin_return_address(0), static_cast<const uintptr_t*>(__builtin_frame_address(0)));
		__real_abort();
	}

	[[noreturn]] __attribute__((noinline)) void __wrap_exit(int status)
	{
		Line("  exit status %d", status);
		ReportEnding("exit()", __builtin_return_address(0), static_cast<const uintptr_t*>(__builtin_frame_address(0)));
		CloseTitle(true);
	}

	[[noreturn]] __attribute__((noinline)) void __wrap__exit(int status)
	{
		Line("  exit status %d", status);
		ReportEnding("_exit()", __builtin_return_address(0), static_cast<const uintptr_t*>(__builtin_frame_address(0)));
		CloseTitle(false);
	}

	[[noreturn]] __attribute__((noinline)) void __wrap__Exit(int status)
	{
		Line("  exit status %d", status);
		ReportEnding("_Exit()", __builtin_return_address(0), static_cast<const uintptr_t*>(__builtin_frame_address(0)));
		CloseTitle(false);
	}
}
