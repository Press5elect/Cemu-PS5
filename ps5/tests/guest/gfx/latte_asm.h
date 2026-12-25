// Cemu-PS5 graphics test - a few words of the Wii U GPU's shader code (R700 ISA), written out by hand.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Only what the test's shaders use: CALL_FS, ALU and TEX clauses, EXPORT and EXPORT_DONE in the
// control flow; ADD, MUL, MAX, MOV, DOT4, MOVA_FLOOR, CUBE, RECIP_IEEE (OP2) and MULADD (OP3) in ALU
// clauses, with uniforms indexed by the address register and uniform blocks; SAMPLE in TEX clauses. Field positions as AMD's R700 ISA document gives them and Cemu's shader decompiler reads
// them (src/Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.cpp). The GPU reads its programs
// little-endian: every word goes through la_word.
// This program is a test tool: it is never part of a release.
#pragma once

#include <stdint.h>

// ---------------------------------------------------------------- program buffer

typedef struct
{
	uint32_t* words; // 32-bit words, in the GPU's byte order
	uint32_t count;  // words written
} LaProgram;

static inline uint32_t la_word(uint32_t v)
{
	return __builtin_bswap32(v);
}

// One 64-bit slot (a CF instruction or an ALU instruction) at slot index `slot`.
static inline void la_slot(LaProgram* p, uint32_t slot, uint32_t w0, uint32_t w1)
{
	p->words[slot * 2 + 0] = la_word(w0);
	p->words[slot * 2 + 1] = la_word(w1);
	if (p->count < slot * 2 + 2)
		p->count = slot * 2 + 2;
}

// ---------------------------------------------------------------- control flow

#define LA_CF_TEX 0x01
#define LA_CF_CALL_FS 0x13
#define LA_CF_EXPORT 0x27
#define LA_CF_EXPORT_DONE 0x28
#define LA_CF_ALU 0x08 // in CF_ALU's own 4-bit field

#define LA_BARRIER (1u << 31)
#define LA_END (1u << 21)

// Export types and bases
#define LA_EXP_PIXEL 0
#define LA_EXP_POS 1
#define LA_EXP_PARAM 2
#define LA_EXP_POS0 60

static inline void la_cf_call_fs(LaProgram* p, uint32_t slot)
{
	la_slot(p, slot, 0, (LA_CF_CALL_FS << 23) | LA_BARRIER);
}

// An ALU clause of `count` instructions (64-bit slots) from slot `addr`.
static inline void la_cf_alu(LaProgram* p, uint32_t slot, uint32_t addr, uint32_t count)
{
	la_slot(p, slot, addr & 0x3FFFFF, ((count - 1) << 18) | (LA_CF_ALU << 26) | LA_BARRIER);
}

// The same, with uniform block `bank`'s first 16 vec4s as LA_BLOCK(0) to LA_BLOCK(15).
static inline void la_cf_alu_block(LaProgram* p, uint32_t slot, uint32_t addr, uint32_t count, uint32_t bank)
{
	la_slot(p, slot, (addr & 0x3FFFFF) | ((bank & 0xF) << 22) | (1u << 30), ((count - 1) << 18) | (LA_CF_ALU << 26) | LA_BARRIER);
}

// A TEX clause of `count` instructions (128 bits each) from slot `addr` (even).
static inline void la_cf_tex(LaProgram* p, uint32_t slot, uint32_t addr, uint32_t count)
{
	const uint32_t c = count - 1;
	la_slot(p, slot, addr, ((c & 7) << 10) | (((c >> 3) & 1) << 19) | (LA_CF_TEX << 23) | LA_BARRIER);
}

// Export GPR `gpr` (all four components) to `type`/`base`.
static inline void la_cf_export(LaProgram* p, uint32_t slot, int done, int end, uint32_t type, uint32_t base, uint32_t gpr)
{
	const uint32_t w0 = (base & 0x1FFF) | (type << 13) | (gpr << 15);
	const uint32_t sel = 0 | (1 << 3) | (2 << 6) | (3 << 9); // x y z w
	const uint32_t w1 = sel | (end ? LA_END : 0) | ((done ? LA_CF_EXPORT_DONE : LA_CF_EXPORT) << 23) | LA_BARRIER;
	la_slot(p, slot, w0, w1);
}

// ---------------------------------------------------------------- ALU

// Sources
#define LA_GPR(n) (n)
#define LA_ZERO 248
#define LA_ONE 249
#define LA_HALF 252
#define LA_LITERAL 253		// the constant after the group (la_literal)
#define LA_BLOCK(n) (128 + (n)) // a vec4 of the clause's uniform block (la_cf_alu_block)
#define LA_C(n) (256 + (n)) // a uniform register (GX2's uniform register mode)

enum { LA_X = 0, LA_Y = 1, LA_Z = 2, LA_W = 3 };

#define LA_OP2_ADD 0x00
#define LA_OP2_MUL 0x01
#define LA_OP2_MAX 0x03
#define LA_OP2_MOV 0x19
#define LA_OP2_MOVA_FLOOR 0x16
#define LA_OP2_DOT4 0x50
#define LA_OP2_CUBE 0x52
#define LA_OP2_RECIP_IEEE 0x66
#define LA_OP3_MULADD 0x10

typedef struct
{
	uint32_t sel, chan, neg, rel;
} LaSrc;

static inline LaSrc la_src(uint32_t sel, uint32_t chan)
{
	LaSrc s = {sel, chan, 0, 0};
	return s;
}

// The register the address register (the group before's MOVA_FLOOR, its x) is further on
static inline LaSrc la_src_rel(uint32_t sel, uint32_t chan)
{
	LaSrc s = {sel, chan, 0, 1};
	return s;
}

static inline uint32_t la_alu_w0(LaSrc a, LaSrc b, int last)
{
	return (a.sel & 0x1FF) | ((a.rel & 1) << 9) | ((b.rel & 1) << 22) | ((a.chan & 3) << 10) | ((a.neg & 1) << 12) | ((b.sel & 0x1FF) << 13) | ((b.chan & 3) << 23) | ((b.neg & 1) << 25) |
		   (last ? (1u << 31) : 0);
}

// OP2: dst.chan = op(a, b); `write` 0 computes without writing (DOT4's other slots).
static inline void la_op2(LaProgram* p, uint32_t slot, uint32_t op, uint32_t dst, uint32_t chan, int write, LaSrc a, LaSrc b, int last)
{
	const uint32_t w1 = ((write ? 1u : 0u) << 4) | ((op & 0x7FF) << 7) | ((dst & 0x7F) << 21) | ((chan & 3) << 29);
	la_slot(p, slot, la_alu_w0(a, b, last), w1);
}

// OP3: dst.chan = op(a, b, c)
static inline void la_op3(LaProgram* p, uint32_t slot, uint32_t op, uint32_t dst, uint32_t chan, LaSrc a, LaSrc b, LaSrc c, int last)
{
	const uint32_t w1 = (c.sel & 0x1FF) | ((c.chan & 3) << 10) | ((c.neg & 1) << 12) | ((op & 0x1F) << 13) | ((dst & 0x7F) << 21) | ((chan & 3) << 29);
	la_slot(p, slot, la_alu_w0(a, b, last), w1);
}

// Two literals after a group: LA_LITERAL's x and y
static inline void la_literal(LaProgram* p, uint32_t slot, float x, float y)
{
	union
	{
		float f;
		uint32_t u;
	} a = {x}, b = {y};
	la_slot(p, slot, a.u, b.u);
}

// A DOT4 group from `slot` (4 slots): dst.chan = dot(a.xyzw, b.xyzw).
static inline void la_dot4(LaProgram* p, uint32_t slot, uint32_t dst, uint32_t chan, uint32_t aSel, uint32_t bSel)
{
	for (uint32_t i = 0; i < 4; ++i)
		la_op2(p, slot + i, LA_OP2_DOT4, dst, i, i == chan, la_src(aSel, i), la_src(bSel, i), i == 3);
}

// ---------------------------------------------------------------- TEX

#define LA_TEX_SAMPLE 0x10

// SAMPLE: dst.xyzw = texture[resource](sampler, src.xy), normalized coordinates; at slot `slot` (even).
// `face` 1 also gives src.z, a cube map's face.
static inline void la_tex_sample_face(LaProgram* p, uint32_t slot, uint32_t dst, uint32_t src, uint32_t resource, uint32_t sampler, int face)
{
	const uint32_t w0 = LA_TEX_SAMPLE | ((resource & 0xFF) << 8) | ((src & 0x7F) << 16);
	const uint32_t w1 = (dst & 0x7F) | (0u << 9) | (1u << 12) | (2u << 15) | (3u << 18) | (0xFu << 28); // dst x y z w; normalized x y z w
	const uint32_t w2 = ((sampler & 0x1F) << 15) | (0u << 20) | (1u << 23) | ((face ? 2u : 4u) << 26) | (4u << 29); // src x y 0 0 (x y z 0)
	la_slot(p, slot, w0, w1);
	la_slot(p, slot + 1, w2, 0);
}

static inline void la_tex_sample(LaProgram* p, uint32_t slot, uint32_t dst, uint32_t src, uint32_t resource, uint32_t sampler)
{
	la_tex_sample_face(p, slot, dst, src, resource, sampler, 0);
}
