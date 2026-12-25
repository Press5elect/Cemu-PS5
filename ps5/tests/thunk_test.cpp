// Cemu-PS5 - host test of the recompiler's host-call thunks (src/platform/ps5/cpu/AbiThunks.cpp).
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// A caller written in assembly calls a thunk exactly as Cemu's generated code does (Microsoft x64:
// arguments in RCX, RDX, R8, R9 and XMM0, 32 bytes of home space), with a sentinel in every register
// a Microsoft callee must keep (RBX, RBP, RDI, RSI, R12-R15, XMM6-XMM15), once with RSP as the
// convention wants it and once 8 bytes off (the generated code's call_imm reaches its callee that
// way). The target, a SysV function, records its arguments and its stack pointer, overwrites every
// register SysV lets it overwrite (RDI, RSI, R8-R11, XMM6-XMM15) and stores with movaps to its own
// stack (which faults unless the thunk realigned it). The test checks:
//   - the arguments arrive in RDI, RSI, RDX, RCX in order, a double in XMM0, the result comes back;
//   - every register the Microsoft caller expects kept is kept;
//   - RSP is 8 mod 16 at the target's entry in both cases (16-byte aligned at the call);
//   - one thunk per target (asked twice, the same address); 300 targets take two 64 KiB chunks;
//   - no executable memory: 0, and nothing counted.
//
//   ps5/tests/run-host-tests.sh runs it (UBSan; the caller changes RBP, which ASan's frames need).

#include "cpu/AbiThunks.h"

#include "host_check.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <sys/mman.h>

struct alignas(16) Ctx
{
	uint64_t thunk;			   // 0
	uint64_t misalign;		   // 8: 0 or 8
	uint64_t args[4];		   // 16: RCX, RDX, R8, R9
	uint64_t sentinel[8];	   // 48: RBX, RBP, RDI, RSI, R12, R13, R14, R15
	uint64_t after[8];		   // 112: the same, after the call
	uint64_t savedRsp;		   // 176
	uint64_t rax;			   // 184
	uint8_t xmmSentinel[10][16]; // 192: XMM6-XMM15
	uint8_t xmmAfter[10][16];	 // 352
	double f0in;			   // 512
	double f0out;			   // 520
	uint64_t targetRsp;		   // 528
	uint64_t targetArgs[4];	   // 536: RDI, RSI, RDX, RCX at the target
	double targetF0;		   // 568
};
static_assert(offsetof(Ctx, misalign) == 8 && offsetof(Ctx, args) == 16 && offsetof(Ctx, sentinel) == 48 &&
				  offsetof(Ctx, after) == 112 && offsetof(Ctx, savedRsp) == 176 && offsetof(Ctx, rax) == 184 &&
				  offsetof(Ctx, xmmSentinel) == 192 && offsetof(Ctx, xmmAfter) == 352 && offsetof(Ctx, f0in) == 512 &&
				  offsetof(Ctx, f0out) == 520 && offsetof(Ctx, targetRsp) == 528 && offsetof(Ctx, targetArgs) == 536 &&
				  offsetof(Ctx, targetF0) == 568,
			  "the assembly below uses these offsets");

extern "C"
{
	Ctx g_ctx;
	void CallMs();		 // calls g_ctx.thunk as the generated code would
	void TargetRecord(); // a SysV target that records and clobbers
	uint64_t TargetCompute(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
	{
		return a * 3 + b * 5 + c * 7 + d * 11;
	}
	double TargetDouble(double x)
	{
		g_ctx.targetF0 = x;
		return 1.0 / x;
	}
}

asm(R"(
	.text
	.globl CallMs
	.type CallMs,@function
	.p2align 4
CallMs:
	push %rbp
	push %rbx
	push %r12
	push %r13
	push %r14
	push %r15
	mov %rsp, g_ctx+176(%rip)
	lea g_ctx(%rip), %rax
	mov 48(%rax), %rbx
	mov 56(%rax), %rbp
	mov 64(%rax), %rdi
	mov 72(%rax), %rsi
	mov 80(%rax), %r12
	mov 88(%rax), %r13
	mov 96(%rax), %r14
	mov 104(%rax), %r15
	movdqu 192(%rax), %xmm6
	movdqu 208(%rax), %xmm7
	movdqu 224(%rax), %xmm8
	movdqu 240(%rax), %xmm9
	movdqu 256(%rax), %xmm10
	movdqu 272(%rax), %xmm11
	movdqu 288(%rax), %xmm12
	movdqu 304(%rax), %xmm13
	movdqu 320(%rax), %xmm14
	movdqu 336(%rax), %xmm15
	movsd 512(%rax), %xmm0
	mov 16(%rax), %rcx
	mov 24(%rax), %rdx
	mov 32(%rax), %r8
	mov 40(%rax), %r9
	mov 0(%rax), %r10
	mov 8(%rax), %r11
	and $-16, %rsp
	sub %r11, %rsp
	sub $32, %rsp
	call *%r10
	lea g_ctx(%rip), %r10
	mov %rbx, 112(%r10)
	mov %rbp, 120(%r10)
	mov %rdi, 128(%r10)
	mov %rsi, 136(%r10)
	mov %r12, 144(%r10)
	mov %r13, 152(%r10)
	mov %r14, 160(%r10)
	mov %r15, 168(%r10)
	mov %rax, 184(%r10)
	movsd %xmm0, 520(%r10)
	movdqu %xmm6, 352(%r10)
	movdqu %xmm7, 368(%r10)
	movdqu %xmm8, 384(%r10)
	movdqu %xmm9, 400(%r10)
	movdqu %xmm10, 416(%r10)
	movdqu %xmm11, 432(%r10)
	movdqu %xmm12, 448(%r10)
	movdqu %xmm13, 464(%r10)
	movdqu %xmm14, 480(%r10)
	movdqu %xmm15, 496(%r10)
	mov 176(%r10), %rsp
	pop %r15
	pop %r14
	pop %r13
	pop %r12
	pop %rbx
	pop %rbp
	ret
	.size CallMs, .-CallMs

	.globl TargetRecord
	.type TargetRecord,@function
	.p2align 4
TargetRecord:
	mov %rsp, g_ctx+528(%rip)
	mov %rdi, g_ctx+536(%rip)
	mov %rsi, g_ctx+544(%rip)
	mov %rdx, g_ctx+552(%rip)
	mov %rcx, g_ctx+560(%rip)
	movsd %xmm0, g_ctx+568(%rip)
	push %rdi
	push %rsi
	push %rdx
	push %rcx
	sub $24, %rsp
	movaps %xmm0, (%rsp)
	add $24, %rsp
	pop %rcx
	pop %rdx
	pop %rsi
	pop %rdi
	sub $8, %rsp
	call TargetCompute
	add $8, %rsp
	movabs $0xbad0bad0bad0bad0, %rdi
	mov %rdi, %rsi
	mov %rdi, %r8
	mov %rdi, %r9
	mov %rdi, %r10
	mov %rdi, %r11
	pcmpeqd %xmm6, %xmm6
	pcmpeqd %xmm7, %xmm7
	pcmpeqd %xmm8, %xmm8
	pcmpeqd %xmm9, %xmm9
	pcmpeqd %xmm10, %xmm10
	pcmpeqd %xmm11, %xmm11
	pcmpeqd %xmm12, %xmm12
	pcmpeqd %xmm13, %xmm13
	pcmpeqd %xmm14, %xmm14
	pcmpeqd %xmm15, %xmm15
	ret
	.size TargetRecord, .-TargetRecord
)");

namespace
{
	void* ExecAlloc(size_t bytes)
	{
		void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		return p == MAP_FAILED ? nullptr : p;
	}

	void* NoExec(size_t)
	{
		return nullptr;
	}

	void Prepare(uintptr_t thunk, uint64_t misalign)
	{
		std::memset(&g_ctx, 0, sizeof(g_ctx));
		g_ctx.thunk = thunk;
		g_ctx.misalign = misalign;
		for (int i = 0; i < 4; i++)
			g_ctx.args[i] = 0x1000 + i * 0x111;
		for (int i = 0; i < 8; i++)
			g_ctx.sentinel[i] = 0x5a5a000000000000ull | (uint64_t(i + 1) << 32) | (0xc0de0000u + i);
		for (int r = 0; r < 10; r++)
			for (int b = 0; b < 16; b++)
				g_ctx.xmmSentinel[r][b] = static_cast<uint8_t>(0x40 + r * 16 + b);
	}

	void CheckKept(const char* what)
	{
		static const char* const kNames[] = {"RBX", "RBP", "RDI", "RSI", "R12", "R13", "R14", "R15"};
		for (int i = 0; i < 8; i++)
			CHECK(g_ctx.after[i] == g_ctx.sentinel[i], "%s: %s kept (0x%llx, was 0x%llx)", what, kNames[i],
				  (unsigned long long)g_ctx.after[i], (unsigned long long)g_ctx.sentinel[i]);
		for (int r = 0; r < 10; r++)
			CHECK(std::memcmp(g_ctx.xmmAfter[r], g_ctx.xmmSentinel[r], 16) == 0, "%s: XMM%d kept", what, 6 + r);
	}
}

int main()
{
	ps5::cpu::SetAbiThunkAllocator(ExecAlloc);

	// Encoding: fits its slot.
	uint8_t bytes[ps5::cpu::kAbiThunkSize];
	CHECK(ps5::cpu::EncodeMsToSysvThunk(bytes, 0x1122334455667788ull) == ps5::cpu::kAbiThunkSize, "a thunk fills its slot");

	const uintptr_t record = ps5::cpu::MsToSysvThunk(reinterpret_cast<uintptr_t>(&TargetRecord));
	CHECK(record != 0, "a thunk for the recording target");
	CHECK((record & 15) == 0, "thunks are 16-byte aligned");
	for (uint64_t misalign : {uint64_t{0}, uint64_t{8}})
	{
		char what[64];
		std::snprintf(what, sizeof(what), "integer call, RSP %s", misalign ? "8 bytes off (call_imm)" : "as the convention wants");
		Prepare(record, misalign);
		g_ctx.f0in = 2.5;
		CallMs();
		for (int i = 0; i < 4; i++)
			CHECK(g_ctx.targetArgs[i] == g_ctx.args[i], "%s: argument %d arrives (0x%llx, sent 0x%llx)", what, i,
				  (unsigned long long)g_ctx.targetArgs[i], (unsigned long long)g_ctx.args[i]);
		CHECK(g_ctx.targetF0 == 2.5, "%s: XMM0 arrives", what);
		CHECK((g_ctx.targetRsp & 15) == 8, "%s: RSP at the target's entry is 8 mod 16 (0x%llx)", what,
			  (unsigned long long)g_ctx.targetRsp);
		const uint64_t want = TargetCompute(g_ctx.args[0], g_ctx.args[1], g_ctx.args[2], g_ctx.args[3]);
		CHECK(g_ctx.rax == want, "%s: the result comes back (0x%llx, want 0x%llx)", what, (unsigned long long)g_ctx.rax,
			  (unsigned long long)want);
		CheckKept(what);
	}

	// One double in, one out (fres_espresso, frsqrte_espresso).
	const uintptr_t fp = ps5::cpu::MsToSysvThunk(reinterpret_cast<uintptr_t>(&TargetDouble));
	for (uint64_t misalign : {uint64_t{0}, uint64_t{8}})
	{
		Prepare(fp, misalign);
		g_ctx.f0in = 8.0;
		CallMs();
		CHECK(g_ctx.targetF0 == 8.0 && g_ctx.f0out == 0.125, "double call: 8.0 in, 0.125 out (got %g in, %g out)",
			  g_ctx.targetF0, g_ctx.f0out);
		CheckKept("double call");
	}

	// One thunk a target; chunks as needed.
	CHECK(ps5::cpu::MsToSysvThunk(reinterpret_cast<uintptr_t>(&TargetRecord)) == record, "the same target, the same thunk");
	auto stats = ps5::cpu::GetAbiThunkStats();
	CHECK(stats.thunks == 2 && stats.chunks == 1, "2 thunks in 1 chunk (%u, %u)", stats.thunks, stats.chunks);
	for (uintptr_t i = 0; i < 298; i++)
		CHECK(ps5::cpu::MsToSysvThunk(0x7000000000ull + i * 64) != 0, "thunk %zu", (size_t)i);
	stats = ps5::cpu::GetAbiThunkStats();
	CHECK(stats.thunks == 300 && stats.chunks == 2 && stats.execBytes == 2 * ps5::cpu::kAbiThunkChunk,
		  "300 thunks take 2 chunks of 64 KiB (%u thunks, %u chunks, %llu bytes)", stats.thunks, stats.chunks,
		  (unsigned long long)stats.execBytes);
	// The first thunks still work after more were made.
	Prepare(record, 8);
	CallMs();
	CHECK(g_ctx.rax == TargetCompute(g_ctx.args[0], g_ctx.args[1], g_ctx.args[2], g_ctx.args[3]), "the first thunk after 300");

	// No executable memory: 0 once the chunk is full, nothing counted.
	ps5::cpu::SetAbiThunkAllocator(NoExec);
	for (uintptr_t i = 0; i < 300; i++)
		ps5::cpu::MsToSysvThunk(0x7100000000ull + i * 64);
	const auto full = ps5::cpu::GetAbiThunkStats();
	CHECK(ps5::cpu::MsToSysvThunk(0x7200000000ull) == 0, "no executable memory: 0");
	CHECK(ps5::cpu::GetAbiThunkStats().chunks == full.chunks, "no chunk counted when none was had");

	std::printf("thunk: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed == 0 ? 0 : 1;
}
