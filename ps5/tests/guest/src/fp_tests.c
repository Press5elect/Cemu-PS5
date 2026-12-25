// Cemu-PS5 guest test - floating-point instructions.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every instruction is written in assembly. Inputs: edge values (zeros, denormals, infinities, NaNs,
// the largest and smallest numbers) and a fixed pseudo-random sequence. Sections:
//   fp-double   fadd/fsub/fmul/fdiv/fmadd/fmsub/fnmadd/fnmsub/fabs/fneg/fnabs/fsel/fmr
//   fp-single   the single forms with single-precision inputs, and frsp
//   fp-wide     the single forms with double inputs (the result depends on how frC is rounded)
//   fp-estimate fres/frsqrte (Espresso's tables)
//   fp-convert  fctiw/fctiwz, low word, in range and out of range
//   fp-compare  fcmpu/fcmpo into a CR field
//   fp-c        compiled C: newlib's sqrt/sin/exp, a 4x4 matrix product, a float sum

#include "report.h"

#include <math.h>

static uint32_t s_rng = 0x9e3779b9u;
static uint32_t rnd(void)
{
	s_rng ^= s_rng << 13;
	s_rng ^= s_rng >> 17;
	s_rng ^= s_rng << 5;
	return s_rng;
}

static const uint64_t kEdgeBits[] = {
	0x0000000000000000ull, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull,
	0x3fd5555555555555ull, 0x7fefffffffffffffull, 0x0010000000000000ull, 0x000fffffffffffffull,
	0x0000000000000001ull, 0x800ffffffffffffeull, 0x7ff0000000000000ull, 0xfff0000000000000ull,
	0x7ff8000000000000ull, 0x7ff4000000000001ull, 0xfff8000000001234ull, 0x47efffffe0000000ull, // single max
	0x3810000000000000ull, 0x36a0000000000000ull, 0x4415af1d78b58c40ull, 0x3e45798ee2308c3aull, // single min, 2^-149, 1e20, 1e-8
};
#define EDGE_COUNT (sizeof(kEdgeBits) / sizeof(kEdgeBits[0]))

static double rnd_double(void)
{
	// sign, an exponent from a band that keeps most results finite, a random mantissa
	const uint64_t hi = rnd(), lo = rnd();
	const uint64_t exponent = 0x3ff - 40 + (hi % 81);
	return gt_double(((hi & 0x80000000ull) << 32) | (exponent << 52) | ((hi & 0xfffffull) << 32) | lo);
}

static double rnd_single(void)
{
	return (double)(float)rnd_double();
}

static double input(unsigned i, unsigned slot, int single)
{
	if (i < EDGE_COUNT)
	{
		const double d = gt_double(kEdgeBits[(i + slot * 7) % EDGE_COUNT]);
		return single ? (double)(float)d : d;
	}
	return single ? rnd_single() : rnd_double();
}

#define FOP1(fn, insn)                                                     \
	static double fn(double a, double b, double c)                         \
	{                                                                      \
		double r;                                                          \
		(void)b;                                                           \
		(void)c;                                                           \
		__asm__ volatile(insn " %0,%1" : "=f"(r) : "f"(a));                \
		return r;                                                          \
	}
#define FOP2(fn, insn)                                                     \
	static double fn(double a, double b, double c)                         \
	{                                                                      \
		double r;                                                          \
		(void)c;                                                           \
		__asm__ volatile(insn " %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));     \
		return r;                                                          \
	}
#define FOP3(fn, insn)                                                     \
	static double fn(double a, double b, double c)                         \
	{                                                                      \
		double r;                                                          \
		__asm__ volatile(insn " %0,%1,%2,%3" : "=f"(r) : "f"(a), "f"(b), "f"(c)); \
		return r;                                                          \
	}

typedef double (*FpFn)(double, double, double);

FOP2(f_fadd, "fadd")
FOP2(f_fsub, "fsub")
FOP2(f_fmul, "fmul")
FOP2(f_fdiv, "fdiv")
FOP3(f_fmadd, "fmadd")
FOP3(f_fmsub, "fmsub")
FOP3(f_fnmadd, "fnmadd")
FOP3(f_fnmsub, "fnmsub")
FOP1(f_fabs, "fabs")
FOP1(f_fneg, "fneg")
FOP1(f_fnabs, "fnabs")
FOP3(f_fsel, "fsel")
FOP1(f_fmr, "fmr")

FOP2(f_fadds, "fadds")
FOP2(f_fsubs, "fsubs")
FOP2(f_fmuls, "fmuls")
FOP2(f_fdivs, "fdivs")
FOP3(f_fmadds, "fmadds")
FOP3(f_fmsubs, "fmsubs")
FOP3(f_fnmadds, "fnmadds")
FOP3(f_fnmsubs, "fnmsubs")
FOP1(f_frsp, "frsp")

FOP1(f_fres, "fres")
FOP1(f_frsqrte, "frsqrte")

FOP1(f_fctiw, "fctiw")
FOP1(f_fctiwz, "fctiwz")

static void run_fp(const char* section, const FpFn* ops, unsigned count, int single, unsigned randomCount, int lowWord)
{
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x9e3779b9u;
	for (unsigned i = 0; i < EDGE_COUNT * EDGE_COUNT + randomCount; i++)
	{
		double a, b, c;
		if (i < EDGE_COUNT * EDGE_COUNT)
		{
			a = input(i / EDGE_COUNT, 0, single);
			b = input(i % EDGE_COUNT, 0, single);
			c = input((i * 3) % EDGE_COUNT, 1, single);
		}
		else
		{
			a = input(~0u, 0, single);
			b = input(~0u, 0, single);
			c = input(~0u, 0, single);
		}
		for (unsigned k = 0; k < count; k++)
		{
			const uint64_t bits = gt_bits64(ops[k](a, b, c));
			if (lowWord)
				gt_hash_u32(&h, (uint32_t)bits);
			else
				gt_hash_u64(&h, bits);
		}
	}
	gt_sum(section, &h);
}

static void compare_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x7f4a7c15u;
	for (unsigned i = 0; i < EDGE_COUNT * EDGE_COUNT + 500; i++)
	{
		const double a = i < EDGE_COUNT * EDGE_COUNT ? input(i / EDGE_COUNT, 0, 0) : rnd_double();
		const double b = i < EDGE_COUNT * EDGE_COUNT ? input(i % EDGE_COUNT, 0, 0) : rnd_double();
		uint32_t cr;
		__asm__ volatile("fcmpu cr2,%1,%2\n\t"
						 "fcmpo cr3,%1,%2\n\t"
						 "mfcr %0"
						 : "=r"(cr)
						 : "f"(a), "f"(b)
						 : "cr2", "cr3");
		gt_hash_u32(&h, cr & 0x00ff0000u);
	}
	gt_sum("fp-compare", &h);
}

static void c_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x2f6b1d3u;
	for (int i = 0; i < 300; i++)
	{
		const double x = (double)(rnd() % 100000) / 977.0;
		gt_hash_f64(&h, sqrt(x));
		gt_hash_f64(&h, sin(x));
		gt_hash_f64(&h, exp(-x / 50.0));
		gt_hash_f32(&h, sqrtf((float)x));
	}
	float m[4][4], n[4][4], p[4][4];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
		{
			m[i][j] = (float)(int)(rnd() % 2001 - 1000) / 7.0f;
			n[i][j] = (float)(int)(rnd() % 2001 - 1000) / 13.0f;
		}
	for (int round = 0; round < 50; round++)
	{
		for (int i = 0; i < 4; i++)
			for (int j = 0; j < 4; j++)
			{
				float s = 0.0f;
				for (int k = 0; k < 4; k++)
					s += m[i][k] * n[k][j];
				p[i][j] = s;
			}
		for (int i = 0; i < 4; i++)
			for (int j = 0; j < 4; j++)
				m[i][j] = p[i][j] * 0.0625f + 0.5f;
	}
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			gt_hash_f32(&h, m[i][j]);
	float sum = 0.0f;
	for (int i = 1; i <= 100000; i++)
		sum += 1.0f / (float)i;
	gt_hash_f32(&h, sum);
	gt_sum("fp-c", &h);
}

void gt_run_float(void)
{
	static const FpFn dbl[] = {f_fadd, f_fsub, f_fmul, f_fdiv, f_fmadd, f_fmsub, f_fnmadd, f_fnmsub, f_fabs, f_fneg, f_fnabs, f_fsel, f_fmr};
	static const FpFn sgl[] = {f_fadds, f_fsubs, f_fmuls, f_fdivs, f_fmadds, f_fmsubs, f_fnmadds, f_fnmsubs, f_frsp};
	static const FpFn est[] = {f_fres, f_frsqrte};
	static const FpFn cvt[] = {f_fctiw, f_fctiwz};
	run_fp("fp-double", dbl, sizeof(dbl) / sizeof(dbl[0]), 0, 1500, 0);
	run_fp("fp-single", sgl, sizeof(sgl) / sizeof(sgl[0]), 1, 1500, 0);
	run_fp("fp-wide", sgl, sizeof(sgl) / sizeof(sgl[0]), 0, 500, 0);
	run_fp("fp-estimate", est, 2, 0, 1500, 0);
	run_fp("fp-convert", cvt, 2, 0, 1500, 1);
	compare_section();
	c_section();
}
