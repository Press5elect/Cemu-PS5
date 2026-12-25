// Cemu-PS5 guest test - paired singles and quantized loads and stores.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Each operation loads its operands with psq_l (GQR0 = 0: two plain floats), runs one paired
// instruction and stores both halves with psq_st, all in one asm block on fixed FPRs 0-3 so the
// compiler never moves a half. Sections:
//   ps-arith    ps_add/sub/mul/div/madd/msub/nmadd/nmsub/neg/abs/nabs/mr/sel/sum0/sum1/muls0/muls1/
//               madds0/madds1/merge00/01/10/11, ps_res, ps_rsqrte
//   ps-compare  ps_cmpu0/cmpu1/cmpo0/cmpo1
//   ps-quant    psq_l/psq_st through GQR1 with u8/s8/u16/s16 and scales, both W forms

#include "report.h"

#include <string.h>

static uint32_t s_rng = 0x85ebca6bu;
static uint32_t rnd(void)
{
	s_rng ^= s_rng << 13;
	s_rng ^= s_rng >> 17;
	s_rng ^= s_rng << 5;
	return s_rng;
}

static const uint32_t kEdge[] = {
	0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x3eaaaaab, 0x7f7fffff, 0x00800000, 0x007fffff,
	0x00000001, 0x7f800000, 0xff800000, 0x7fc00000, 0x7fa00001, 0x4b000001, 0xc2c80000, 0x3a83126f,
};
#define EDGE_COUNT (sizeof(kEdge) / sizeof(kEdge[0]))

static float rnd_float(void)
{
	const uint32_t r = rnd();
	const uint32_t exponent = 127 - 20 + (r >> 8) % 41;
	return gt_float((r & 0x80000000u) | (exponent << 23) | (rnd() & 0x7fffffu));
}

// GCC writes ".machine ppc" for -mcpu=750; the paired-single mnemonics need the 750CL.
#define PS_BEGIN ".machine push\n\t.machine \"750cl\"\n\t"
#define PS_END "\n\t.machine pop"

static void set_gqr0_plain(void)
{
	__asm__ volatile("li 0,0\n\tmtspr 912,0" ::: "r0");
}

// out = op(a, b, c) on pairs; operands in FPR 1 (a), 2 (b), 3 (c), result in FPR 0.
#define PS_OP(fn, text)                                                                            \
	static void fn(const float* a, const float* b, const float* c, float* out)                     \
	{                                                                                              \
		__asm__ volatile(PS_BEGIN "psq_l 1,0(%0),0,0\n\t"                                                \
						 "psq_l 2,0(%1),0,0\n\t"                                                   \
						 "psq_l 3,0(%2),0,0\n\t"                                                   \
						 "psq_l 0,0(%2),0,0\n\t" text "\n\t"                                       \
						 "psq_st 0,0(%3),0,0" PS_END                                                   \
						 :                                                                         \
						 : "b"(a), "b"(b), "b"(c), "b"(out)                                        \
						 : "fr0", "fr1", "fr2", "fr3", "memory");                                  \
	}

typedef void (*PsFn)(const float*, const float*, const float*, float*);

PS_OP(p_add, "ps_add 0,1,2")
PS_OP(p_sub, "ps_sub 0,1,2")
PS_OP(p_mul, "ps_mul 0,1,3")
PS_OP(p_div, "ps_div 0,1,2")
PS_OP(p_madd, "ps_madd 0,1,3,2")
PS_OP(p_msub, "ps_msub 0,1,3,2")
PS_OP(p_nmadd, "ps_nmadd 0,1,3,2")
PS_OP(p_nmsub, "ps_nmsub 0,1,3,2")
PS_OP(p_neg, "ps_neg 0,1")
PS_OP(p_abs, "ps_abs 0,1")
PS_OP(p_nabs, "ps_nabs 0,1")
PS_OP(p_mr, "ps_mr 0,2")
PS_OP(p_sel, "ps_sel 0,1,3,2")
PS_OP(p_sum0, "ps_sum0 0,1,3,2")
PS_OP(p_sum1, "ps_sum1 0,1,3,2")
PS_OP(p_muls0, "ps_muls0 0,1,3")
PS_OP(p_muls1, "ps_muls1 0,1,3")
PS_OP(p_madds0, "ps_madds0 0,1,3,2")
PS_OP(p_madds1, "ps_madds1 0,1,3,2")
PS_OP(p_merge00, "ps_merge00 0,1,2")
PS_OP(p_merge01, "ps_merge01 0,1,2")
PS_OP(p_merge10, "ps_merge10 0,1,2")
PS_OP(p_merge11, "ps_merge11 0,1,2")
PS_OP(p_res, "ps_res 0,1")
PS_OP(p_rsqrte, "ps_rsqrte 0,1")

static void fill(float* v, unsigned i, unsigned slot)
{
	if (i < EDGE_COUNT * EDGE_COUNT)
	{
		v[0] = gt_float(kEdge[(i / EDGE_COUNT + slot * 5) % EDGE_COUNT]);
		v[1] = gt_float(kEdge[(i % EDGE_COUNT + slot * 3) % EDGE_COUNT]);
	}
	else
	{
		v[0] = rnd_float();
		v[1] = rnd_float();
	}
}

static void arith_section(void)
{
	static const PsFn ops[] = {p_add, p_sub, p_mul, p_div, p_madd, p_msub, p_nmadd, p_nmsub, p_neg, p_abs, p_nabs, p_mr, p_sel,
							   p_sum0, p_sum1, p_muls0, p_muls1, p_madds0, p_madds1, p_merge00, p_merge01, p_merge10, p_merge11,
							   p_res, p_rsqrte};
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x85ebca6bu;
	set_gqr0_plain();
	float a[2] __attribute__((aligned(8))), b[2] __attribute__((aligned(8))), c[2] __attribute__((aligned(8))),
		out[2] __attribute__((aligned(8)));
	for (unsigned i = 0; i < EDGE_COUNT * EDGE_COUNT + 1500; i++)
	{
		fill(a, i, 0);
		fill(b, i, 1);
		fill(c, i, 2);
		for (unsigned k = 0; k < sizeof(ops) / sizeof(ops[0]); k++)
		{
			ops[k](a, b, c, out);
			gt_hash_f32(&h, out[0]);
			gt_hash_f32(&h, out[1]);
		}
	}
	gt_sum("ps-arith", &h);
}

static void compare_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	set_gqr0_plain();
	float a[2] __attribute__((aligned(8))), b[2] __attribute__((aligned(8)));
	for (unsigned i = 0; i < EDGE_COUNT * EDGE_COUNT + 400; i++)
	{
		fill(a, i, 0);
		fill(b, i, 1);
		uint32_t cr;
		__asm__ volatile(PS_BEGIN "psq_l 1,0(%1),0,0\n\t"
						 "psq_l 2,0(%2),0,0\n\t"
						 "ps_cmpu0 cr2,1,2\n\t"
						 "ps_cmpu1 cr3,1,2\n\t"
						 "ps_cmpo0 cr4,1,2\n\t"
						 "ps_cmpo1 cr5,1,2\n\t"
						 "mfcr %0" PS_END
						 : "=r"(cr)
						 : "b"(a), "b"(b)
						 : "fr1", "fr2", "cr2", "cr3", "cr4", "cr5");
		gt_hash_u32(&h, cr & 0x00ffff00u);
	}
	gt_sum("ps-compare", &h);
}

static void quant_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	// GQR layout: load type bits 16-18, load scale 24-29, store type 0-2, store scale 8-13.
	// Types: 0 float, 4 u8, 5 u16, 6 s8, 7 s16.
	static const uint8_t types[] = {4, 5, 6, 7};
	static const uint8_t scales[] = {0, 1, 7, 63, 32};
	static uint8_t src[16] __attribute__((aligned(8)));
	static uint8_t dst[16] __attribute__((aligned(8)));
	s_rng = 0x3c6ef372u;
	for (unsigned t = 0; t < sizeof(types); t++)
		for (unsigned s = 0; s < sizeof(scales); s++)
		{
			const uint32_t gqr = ((uint32_t)types[t] << 16) | ((uint32_t)scales[s] << 24) | types[t] | ((uint32_t)scales[s] << 8);
			for (int round = 0; round < 40; round++)
			{
				for (int i = 0; i < 16; i++)
					src[i] = (uint8_t)rnd();
				memset(dst, 0, sizeof(dst));
				float pair[2] __attribute__((aligned(8)));
				float single[2] __attribute__((aligned(8)));
				__asm__ volatile(PS_BEGIN "mtspr 913,%4\n\t"     // GQR1
								 "psq_l 1,0(%0),0,1\n\t"  // a pair
								 "psq_l 2,4(%0),1,1\n\t"  // one value, ps1 = 1.0
								 "ps_add 3,1,2\n\t"
								 "psq_st 3,0(%1),0,1\n\t"
								 "psq_st 1,8(%1),1,1\n\t"
								 "li 0,0\n\t"
								 "mtspr 913,0\n\t"
								 "psq_st 1,0(%2),0,1\n\t" // GQR1 = 0 now: plain floats
								 "psq_st 2,0(%3),0,1" PS_END
								 :
								 : "b"(src), "b"(dst), "b"(pair), "b"(single), "r"(gqr)
								 : "r0", "fr1", "fr2", "fr3", "memory");
				for (int i = 0; i < 16; i++)
					gt_hash_u32(&h, dst[i]);
				gt_hash_f32(&h, pair[0]);
				gt_hash_f32(&h, pair[1]);
				gt_hash_f32(&h, single[0]);
				gt_hash_f32(&h, single[1]);
			}
		}
	gt_sum("ps-quant", &h);
}

void gt_run_paired(void)
{
	arith_section();
	compare_section();
	quant_section();
}
