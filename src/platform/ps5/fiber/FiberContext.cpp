// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the switch between fibers. See FiberContext.h.

#include "fiber/FiberContext.h"

#include "cpu/fp_env.h"

// rdi: SavedContext* leaving, rsi: const SavedContext* entering. The control words are only loaded when they differ:
// ldmxcsr and fldcw cost more than the rest of the switch, and most fibers run with the same ones.
asm(R"(
	.text
	.p2align 5
	.globl CemuPS5_FiberSwitch
	.hidden CemuPS5_FiberSwitch
	.type CemuPS5_FiberSwitch, @function
CemuPS5_FiberSwitch:
	movq	%rsp, 0x00(%rdi)
	movq	%rbp, 0x08(%rdi)
	movq	%rbx, 0x10(%rdi)
	movq	%r12, 0x18(%rdi)
	movq	%r13, 0x20(%rdi)
	movq	%r14, 0x28(%rdi)
	movq	%r15, 0x30(%rdi)
	stmxcsr	0x38(%rdi)
	fnstcw	0x3c(%rdi)
	movl	0x38(%rsi), %eax
	cmpl	0x38(%rdi), %eax
	je	1f
	ldmxcsr	0x38(%rsi)
1:	movzwl	0x3c(%rsi), %eax
	cmpw	0x3c(%rdi), %ax
	je	2f
	fldcw	0x3c(%rsi)
2:	movq	0x00(%rsi), %rsp
	movq	0x08(%rsi), %rbp
	movq	0x10(%rsi), %rbx
	movq	0x18(%rsi), %r12
	movq	0x20(%rsi), %r13
	movq	0x28(%rsi), %r14
	movq	0x30(%rsi), %r15
	retq
	.size CemuPS5_FiberSwitch, . - CemuPS5_FiberSwitch

	.p2align 4
	.hidden CemuPS5_FiberBegin
	.globl CemuPS5_FiberBegin
	.type CemuPS5_FiberBegin, @function
CemuPS5_FiberBegin:
	movq	%r12, %rdi
	callq	*%rbx
	ud2
	.size CemuPS5_FiberBegin, . - CemuPS5_FiberBegin
)");

extern "C" void CemuPS5_FiberBegin(); // where a new fiber starts: rbx holds its entry, r12 the argument

namespace ps5::fiber
{
	SavedContext NewContext(void* stackEnd, void (*entry)(void*), void* argument)
	{
		// The switch's return takes the address of FiberBegin off the stack and leaves it 16-byte aligned, as its call
		// wants it. The zero above it ends a walk up the frames.
		auto* const top = reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(stackEnd) & ~uintptr_t(15));
		top[-1] = top[-2] = 0;
		top[-3] = reinterpret_cast<uint64_t>(&CemuPS5_FiberBegin);

		SavedContext context;
		context.rsp = reinterpret_cast<uint64_t>(&top[-3]);
		context.rbx = reinterpret_cast<uint64_t>(entry);
		context.r12 = reinterpret_cast<uint64_t>(argument);
		uint32_t mxcsr;
		asm volatile("stmxcsr %0\n\tfnstcw %1" : "=m"(mxcsr), "=m"(context.x87Control));
		context.mxcsr = ps5::cpu::GuestMxcsr(mxcsr);
		return context;
	}
}
