// Cemu-PS5 guest test - floating-point probes, one line each.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The cases where emulators differ, printed bit for bit so a difference names itself:
//   denormal inputs and results in double and single arithmetic (the host's FTZ/DAZ setting shows here)
//   frsp, stfs and lfs of denormals and of numbers out of single range
//   the four rounding modes (mtfsfi 7,RN) on fadd, fmul, fadds, frsp and fctiw
//   NaN payloads through arithmetic, frsp and stfs; the sign of zero results
//   mffs after a plain operation (the FPSCR bits the emulator keeps)

#include "report.h"

static double d(uint64_t bits)
{
	return gt_double(bits);
}

static double p_fadd(double a, double b)
{
	double r;
	__asm__ volatile("fadd %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fsub(double a, double b)
{
	double r;
	__asm__ volatile("fsub %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fmul(double a, double b)
{
	double r;
	__asm__ volatile("fmul %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fdiv(double a, double b)
{
	double r;
	__asm__ volatile("fdiv %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fadds(double a, double b)
{
	double r;
	__asm__ volatile("fadds %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fmuls(double a, double b)
{
	double r;
	__asm__ volatile("fmuls %0,%1,%2" : "=f"(r) : "f"(a), "f"(b));
	return r;
}
static double p_fmadd(double a, double c, double b)
{
	double r;
	__asm__ volatile("fmadd %0,%1,%2,%3" : "=f"(r) : "f"(a), "f"(c), "f"(b));
	return r;
}
static double p_frsp(double a)
{
	double r;
	__asm__ volatile("frsp %0,%1" : "=f"(r) : "f"(a));
	return r;
}
static uint32_t p_fctiw(double a)
{
	double r;
	__asm__ volatile("fctiw %0,%1" : "=f"(r) : "f"(a));
	return (uint32_t)gt_bits64(r);
}
// stfs of a double register, read back as bits
static uint32_t p_stfs(double a)
{
	uint32_t out;
	__asm__ volatile("stfs %1,0(%0)" : : "b"(&out), "f"(a) : "memory");
	return out;
}
// lfs of single bits, as the double register holds it
static uint64_t p_lfs(uint32_t bits)
{
	double r;
	__asm__ volatile("lfs %0,0(%1)" : "=f"(r) : "b"(&bits) : "memory");
	return gt_bits64(r);
}
static uint32_t p_mffs(void)
{
	double r;
	__asm__ volatile("mffs %0" : "=f"(r));
	return (uint32_t)gt_bits64(r);
}

static void set_rounding(int mode)
{
	switch (mode)
	{
	case 0: __asm__ volatile("mtfsfi 7,0"); break;
	case 1: __asm__ volatile("mtfsfi 7,1"); break;
	case 2: __asm__ volatile("mtfsfi 7,2"); break;
	default: __asm__ volatile("mtfsfi 7,3"); break;
	}
}

void gt_run_probe(void)
{
	const double dmin = d(0x0010000000000000ull);    // smallest normal double
	const double dden = d(0x0008000000000000ull);    // a denormal double
	const double dtiny = d(0x0000000000000001ull);   // smallest denormal double
	const double sden = d(0x3800000000000000ull);    // 2^-127, a single denormal
	const double stiny = d(0x36a0000000000000ull);   // 2^-149, smallest single denormal
	const double shalf = d(0x3690000000000000ull);   // 2^-150, rounds to 0 or 2^-149
	const double snorm = d(0x3810000000000000ull);   // 2^-126, smallest normal single
	const double big = d(0x47f0000000000000ull);     // 2^128, past single range

	gt_probe64("den-dadd", gt_bits64(p_fadd(dden, dden)));
	gt_probe64("den-dsub", gt_bits64(p_fsub(dmin, dden)));
	gt_probe64("den-dmul", gt_bits64(p_fmul(dmin, 0.5)));
	gt_probe64("den-dmul-in", gt_bits64(p_fmul(dden, 4.0)));
	gt_probe64("den-ddiv", gt_bits64(p_fdiv(dtiny, 2.0)));
	gt_probe64("den-dmadd", gt_bits64(p_fmadd(dden, 1.0, dden)));
	gt_probe64("den-sadd", gt_bits64(p_fadds(sden, sden)));
	gt_probe64("den-smul", gt_bits64(p_fmuls(snorm, 0.5)));
	gt_probe64("den-smul-in", gt_bits64(p_fmuls(sden, 4.0)));
	gt_probe64("den-smul-tiny", gt_bits64(p_fmuls(stiny, 0.5)));
	gt_probe64("frsp-den", gt_bits64(p_frsp(sden)));
	gt_probe64("frsp-half", gt_bits64(p_frsp(shalf)));
	gt_probe64("frsp-dden", gt_bits64(p_frsp(dden)));
	gt_probe64("frsp-big", gt_bits64(p_frsp(big)));
	gt_probe32("stfs-den", p_stfs(sden));
	gt_probe32("stfs-dden", p_stfs(dden));
	gt_probe32("stfs-big", p_stfs(big));
	gt_probe64("lfs-den", p_lfs(0x00400000u));
	gt_probe64("lfs-snan", p_lfs(0x7f800001u));

	static const char* const names[] = {"rn-near", "rn-zero", "rn-up", "rn-down"};
	for (int mode = 0; mode < 4; mode++)
	{
		char name[32];
		set_rounding(mode);
		const double third = p_fdiv(1.0, 3.0);
		const double negThird = p_fdiv(-1.0, 3.0);
		const uint64_t add = gt_bits64(p_fadd(1.0, d(0x3ca0000000000001ull)));
		const uint64_t mul = gt_bits64(p_fmul(third, 3.0));
		const uint64_t adds = gt_bits64(p_fadds(1.0, d(0x3e70000000000001ull)));
		const uint64_t rsp = gt_bits64(p_frsp(negThird));
		const uint32_t cti = p_fctiw(2.5);
		const uint32_t ctn = p_fctiw(-2.5);
		set_rounding(0);
		for (int k = 0; k < 6; k++)
		{
			const char* what[] = {"add", "mul", "adds", "frsp", "fctiw", "fctiw-neg"};
			int i = 0;
			for (const char* p = names[mode]; *p; p++)
				name[i++] = *p;
			name[i++] = '-';
			for (const char* p = what[k]; *p; p++)
				name[i++] = *p;
			name[i] = 0;
			if (k == 0)
				gt_probe64(name, add);
			else if (k == 1)
				gt_probe64(name, mul);
			else if (k == 2)
				gt_probe64(name, adds);
			else if (k == 3)
				gt_probe64(name, rsp);
			else if (k == 4)
				gt_probe32(name, cti);
			else
				gt_probe32(name, ctn);
		}
	}

	const double qnan = d(0x7ff8000000001234ull);
	const double snan = d(0x7ff4000000005678ull);
	gt_probe64("nan-qadd", gt_bits64(p_fadd(qnan, 1.0)));
	gt_probe64("nan-sadd", gt_bits64(p_fadd(snan, 1.0)));
	gt_probe64("nan-both", gt_bits64(p_fadd(1.0 * 0 + snan, qnan)));
	gt_probe64("nan-gen", gt_bits64(p_fsub(d(0x7ff0000000000000ull), d(0x7ff0000000000000ull))));
	gt_probe64("nan-zdiv", gt_bits64(p_fdiv(0.0, 0.0)));
	gt_probe64("nan-frsp", gt_bits64(p_frsp(qnan)));
	gt_probe64("nan-frsp-s", gt_bits64(p_frsp(snan)));
	gt_probe32("nan-stfs", p_stfs(qnan));
	gt_probe32("nan-stfs-s", p_stfs(snan));
	gt_probe64("nan-fadds", gt_bits64(p_fadds(qnan, 1.0)));
	gt_probe64("zero-sub", gt_bits64(p_fsub(1.0, 1.0)));
	gt_probe64("zero-negadd", gt_bits64(p_fadd(-0.0, -0.0)));
	gt_probe64("zero-mul", gt_bits64(p_fmul(-1.0, 0.0)));
	gt_probe64("zero-madd", gt_bits64(p_fmadd(-1.0, 0.0, 0.0)));
	gt_probe64("zero-frsp", gt_bits64(p_frsp(-dtiny)));

	set_rounding(0);
	__asm__ volatile("mtfsb0 3\n\tmtfsb0 4\n\tmtfsb0 5\n\tmtfsb0 6\n\tmtfsb0 7\n\tmtfsb0 8\n\tmtfsb0 9");
	(void)p_fadd(1.0, 2.0);
	gt_probe32("mffs-plain", p_mffs());
	(void)p_fdiv(1.0, 3.0);
	gt_probe32("mffs-inexact", p_mffs());
	set_rounding(0);
}
