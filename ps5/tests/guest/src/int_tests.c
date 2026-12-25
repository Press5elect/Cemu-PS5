// Cemu-PS5 guest test - integer instructions and integer C code.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Each instruction is written in assembly so the compiler cannot pick another: XER (SO, OV, CA) is
// set before it and read after it, and CR0 is read after the record forms. Inputs: edge values and a
// fixed pseudo-random sequence (xorshift32, seed 0x2545f491). Sections:
//   int-arith   add/subf/neg/mullw/mulhw/mulhwu/divw/divwu (no division by zero) and their o. forms
//   int-carry   addc/adde/addze/addme/subfc/subfe/subfze/subfme/addic/subfic with CA in and out
//   int-logic   and/andc/or/orc/xor/nor/nand/eqv/cntlzw/extsb/extsh and record forms
//   int-shift   slw/srw/sraw (amounts 0-63), srawi, rlwinm/rlwimi/rlwnm forms
//   int-compare cmpw/cmplw/cmpwi/cmplwi into CR fields
//   int-divedge divw/divwu by zero and 0x80000000 / -1 (undefined on the hardware; Cemu's answer)
//   int-memory  byte-reversed and sign-extending loads, stores, lmw/stmw, lwarx/stwcx.
//   int-c       compiled C: CRC-32, 64-bit multiply and divide (libgcc), a sort

#include "report.h"

#include <stdlib.h>
#include <string.h>

#define XER_MASK 0xe000007fu

static uint32_t s_rng = 0x2545f491u;
static uint32_t rnd(void)
{
	s_rng ^= s_rng << 13;
	s_rng ^= s_rng >> 17;
	s_rng ^= s_rng << 5;
	return s_rng;
}

static const uint32_t kEdge[] = {
	0x00000000, 0x00000001, 0xffffffff, 0x7fffffff, 0x80000000, 0x80000001, 0x0000ffff, 0x00008000,
	0xffff8000, 0x00007fff, 0x12345678, 0x87654321, 0x0000001f, 0x00000020, 0x0000003f, 0xfffffffe,
};
#define EDGE_COUNT (sizeof(kEdge) / sizeof(kEdge[0]))

// r = op(a, b) with XER set to xin before; XER and CR after.
#define OP2(fn, insn)                                                                              \
	static uint32_t fn(uint32_t a, uint32_t b, uint32_t xin, uint32_t* xout, uint32_t* cr)         \
	{                                                                                              \
		uint32_t r, x, c;                                                                          \
		__asm__ volatile("mtxer %5\n\t" insn " %0,%3,%4\n\tmfxer %1\n\tmfcr %2"                    \
						 : "=&r"(r), "=&r"(x), "=&r"(c)                                            \
						 : "r"(a), "r"(b), "r"(xin)                                                \
						 : "xer", "cr0");                                                          \
		*xout = x & XER_MASK;                                                                      \
		*cr = c >> 28;                                                                             \
		return r;                                                                                  \
	}
#define OP1(fn, insn)                                                                              \
	static uint32_t fn(uint32_t a, uint32_t b, uint32_t xin, uint32_t* xout, uint32_t* cr)         \
	{                                                                                              \
		uint32_t r, x, c;                                                                          \
		(void)b;                                                                                   \
		__asm__ volatile("mtxer %4\n\t" insn " %0,%3\n\tmfxer %1\n\tmfcr %2"                       \
						 : "=&r"(r), "=&r"(x), "=&r"(c)                                            \
						 : "r"(a), "r"(xin)                                                        \
						 : "xer", "cr0");                                                          \
		*xout = x & XER_MASK;                                                                      \
		*cr = c >> 28;                                                                             \
		return r;                                                                                  \
	}
// rlwimi: r starts as b.
#define OPI(fn, insn)                                                                              \
	static uint32_t fn(uint32_t a, uint32_t b, uint32_t xin, uint32_t* xout, uint32_t* cr)         \
	{                                                                                              \
		uint32_t r = b, x, c;                                                                      \
		__asm__ volatile("mtxer %4\n\t" insn "\n\tmfxer %1\n\tmfcr %2"                             \
						 : "+&r"(r), "=&r"(x), "=&r"(c)                                            \
						 : "r"(a), "r"(xin)                                                        \
						 : "xer", "cr0");                                                          \
		*xout = x & XER_MASK;                                                                      \
		*cr = c >> 28;                                                                             \
		return r;                                                                                  \
	}

typedef uint32_t (*OpFn)(uint32_t, uint32_t, uint32_t, uint32_t*, uint32_t*);

OP2(op_add, "add")
OP2(op_add_, "add.")
OP2(op_addo, "addo")
OP2(op_addo_, "addo.")
OP2(op_subf, "subf")
OP2(op_subfo_, "subfo.")
OP1(op_neg, "neg")
OP1(op_nego_, "nego.")
OP2(op_mullw, "mullw")
OP2(op_mullwo_, "mullwo.")
OP2(op_mulhw, "mulhw")
OP2(op_mulhwu_, "mulhwu.")
OP2(op_divw, "divw")
OP2(op_divwu, "divwu")
OP2(op_divwo_, "divwo.")
OP2(op_divwuo, "divwuo")

OP2(op_addc, "addc")
OP2(op_addco_, "addco.")
OP2(op_adde, "adde")
OP2(op_adde_, "adde.")
OP1(op_addze, "addze")
OP1(op_addme, "addme")
OP2(op_subfc, "subfc")
OP2(op_subfe, "subfe")
OP2(op_subfeo_, "subfeo.")
OP1(op_subfze, "subfze")
OP1(op_subfme, "subfme")
OP1(op_addic, "addic %0,%3,-7\n\t#")
OP1(op_addic_, "addic. %0,%3,0x1234\n\t#")
OP1(op_subfic, "subfic %0,%3,100\n\t#")

OP2(op_and, "and")
OP2(op_and_, "and.")
OP2(op_andc, "andc")
OP2(op_or, "or")
OP2(op_orc, "orc")
OP2(op_xor_, "xor.")
OP2(op_nor, "nor")
OP2(op_nand, "nand")
OP2(op_eqv, "eqv")
OP1(op_cntlzw, "cntlzw")
OP1(op_cntlzw_, "cntlzw.")
OP1(op_extsb, "extsb")
OP1(op_extsh_, "extsh.")
OP1(op_andi_, "andi. %0,%3,0x8f0f\n\t#")
OP1(op_andis_, "andis. %0,%3,0x8001\n\t#")
OP1(op_ori, "ori %0,%3,0x5555\n\t#")
OP1(op_xoris, "xoris %0,%3,0xa5a5\n\t#")
OP1(op_mulli, "mulli %0,%3,-12345\n\t#")

OP2(op_slw, "slw")
OP2(op_srw, "srw")
OP2(op_sraw, "sraw")
OP2(op_sraw_, "sraw.")
OP2(op_slw_, "slw.")
OP1(op_srawi0, "srawi %0,%3,0\n\t#")
OP1(op_srawi1, "srawi %0,%3,1\n\t#")
OP1(op_srawi7, "srawi. %0,%3,7\n\t#")
OP1(op_srawi31, "srawi %0,%3,31\n\t#")
OP1(op_rlwinm1, "rlwinm %0,%3,0,24,31\n\t#")
OP1(op_rlwinm2, "rlwinm %0,%3,13,5,22\n\t#")
OP1(op_rlwinm3, "rlwinm %0,%3,31,1,31\n\t#")
OP1(op_rlwinm4, "rlwinm. %0,%3,8,28,3\n\t#") // a wrapping mask
OP1(op_rlwinm5, "rlwinm %0,%3,4,0,27\n\t#")
OPI(op_rlwimi1, "rlwimi %0,%3,8,16,23")
OPI(op_rlwimi2, "rlwimi. %0,%3,0,0,0")
OPI(op_rlwimi3, "rlwimi %0,%3,27,30,2") // a wrapping mask
OP2(op_rlwnm1, "rlwnm %0,%3,%4,0,31\n\t#")
OP2(op_rlwnm2, "rlwnm. %0,%3,%4,20,5\n\t#") // a wrapping mask

static void run_ops(const char* section, const OpFn* ops, int count, int carryIn, int divide)
{
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x2545f491u;
	for (int pass = 0; pass < 2; pass++)
	{
		for (unsigned i = 0; i < EDGE_COUNT + 600; i++)
		{
			for (unsigned j = 0; j < (i < EDGE_COUNT ? EDGE_COUNT : 1); j++)
			{
				const uint32_t a = i < EDGE_COUNT ? kEdge[i] : rnd();
				uint32_t b = i < EDGE_COUNT ? kEdge[j] : rnd();
				if (pass == 1)
					b &= 0x3f; // shift amounts, small divisors
				if (divide && (b == 0 || (a == 0x80000000u && b == 0xffffffffu)))
					continue;
				// XER in: CA (and SO) on the second pass when asked
				const uint32_t xin = (carryIn && pass == 1) ? 0xa0000000u : (carryIn ? (a & 1 ? 0x20000000u : 0) : 0);
				for (int k = 0; k < count; k++)
				{
					uint32_t x, c;
					const uint32_t r = ops[k](a, b, xin, &x, &c);
					gt_hash_u32(&h, r);
					gt_hash_u32(&h, x);
					gt_hash_u32(&h, c);
				}
			}
		}
	}
	gt_sum(section, &h);
}

static void compare_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	s_rng = 0x51f15e5u;
	for (unsigned i = 0; i < EDGE_COUNT + 800; i++)
		for (unsigned j = 0; j < (i < EDGE_COUNT ? EDGE_COUNT : 1); j++)
		{
			const uint32_t a = i < EDGE_COUNT ? kEdge[i] : rnd();
			const uint32_t b = i < EDGE_COUNT ? kEdge[j] : rnd();
			uint32_t c;
			__asm__ volatile("mtxer %3\n\t"
							 "cmpw cr2,%1,%2\n\t"
							 "cmplw cr3,%1,%2\n\t"
							 "cmpwi cr4,%1,-5\n\t"
							 "cmplwi cr5,%1,0x8000\n\t"
							 "crxor 4*cr6+eq,4*cr2+lt,4*cr3+gt\n\t"
							 "mfcr %0"
							 : "=r"(c)
							 : "r"(a), "r"(b), "r"((a ^ b) & 0x80000000u)
							 : "cr2", "cr3", "cr4", "cr5", "cr6", "xer");
			gt_hash_u32(&h, c & 0x00ffff00u);
		}
	gt_sum("int-compare", &h);
}

static void divide_edges(void)
{
	GtHash h;
	gt_hash_init(&h);
	static const OpFn ops[] = {op_divw, op_divwu, op_divwo_, op_divwuo};
	const uint32_t pairs[][2] = {{0, 0}, {1, 0}, {0xffffffff, 0}, {0x80000000, 0}, {0x7fffffff, 0}, {0x80000000, 0xffffffff}, {0x12345678, 0}};
	for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++)
		for (unsigned k = 0; k < 4; k++)
		{
			uint32_t x, c;
			const uint32_t r = ops[k](pairs[i][0], pairs[i][1], 0, &x, &c);
			gt_hash_u32(&h, r);
			gt_hash_u32(&h, x);
			gt_hash_u32(&h, c);
		}
	gt_sum("int-divedge", &h);
}

static void memory_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	static uint8_t buf[64] __attribute__((aligned(32)));
	for (int i = 0; i < 64; i++)
		buf[i] = (uint8_t)(i * 37 + 11);
	for (int o = 0; o < 32; o += 2)
	{
		uint32_t w, hz, ha, b;
		uint32_t addr = (uint32_t)(buf + o);
		__asm__ volatile("lwbrx %0,0,%4\n\t"
						 "lhbrx %1,0,%4\n\t"
						 "lha %2,0(%4)\n\t"
						 "lbz %3,1(%4)"
						 : "=&r"(w), "=&r"(hz), "=&r"(ha), "=&r"(b)
						 : "b"(addr)
						 : "memory");
		gt_hash_u32(&h, w);
		gt_hash_u32(&h, hz);
		gt_hash_u32(&h, ha);
		gt_hash_u32(&h, b);
	}
	uint32_t out[4] = {0};
	__asm__ volatile("stwbrx %1,0,%0\n\t"
					 "sthbrx %1,0,%2\n\t"
					 "stb %1,9(%0)"
					 :
					 : "b"(out), "r"(0x11223344u), "b"((uint32_t)out + 4)
					 : "memory");
	gt_hash_u32(&h, out[0]);
	gt_hash_u32(&h, out[1] & 0xffff00ffu);
	// lwarx / stwcx.: one reservation, then a store that must fail without one
	static uint32_t word;
	word = 5;
	uint32_t got, cr;
	__asm__ volatile("lwarx %0,0,%2\n\t"
					 "addi %0,%0,3\n\t"
					 "stwcx. %0,0,%2\n\t"
					 "mfcr %1"
					 : "=&r"(got), "=&r"(cr)
					 : "b"(&word)
					 : "cr0", "memory");
	gt_hash_u32(&h, word);
	gt_hash_u32(&h, (cr >> 28) & 0xe); // EQ set: stored (SO left out)
	gt_sum("int-memory", &h);
}

static uint32_t crc32(const uint8_t* data, size_t size)
{
	uint32_t crc = 0xffffffffu;
	for (size_t i = 0; i < size; i++)
	{
		crc ^= data[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
	}
	return ~crc;
}

static int compare_u32(const void* a, const void* b)
{
	const uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
	return x < y ? -1 : x > y;
}

static void c_section(void)
{
	GtHash h;
	gt_hash_init(&h);
	const size_t size = 64 * 1024;
	uint8_t* data = (uint8_t*)malloc(size);
	s_rng = 0x1234567u;
	for (size_t i = 0; i < size; i++)
		data[i] = (uint8_t)rnd();
	gt_hash_u32(&h, crc32(data, size));
	free(data);
	uint64_t acc = 0x0123456789abcdefull;
	for (int i = 0; i < 4000; i++)
	{
		const uint64_t a = ((uint64_t)rnd() << 32) | rnd();
		const uint64_t b = (((uint64_t)rnd() << 32) | rnd()) | 1;
		acc = acc * 6364136223846793005ull + (a / b) + (a % (b >> 7 | 1));
		const int64_t s = (int64_t)a >> 3;
		acc ^= (uint64_t)(s / (int64_t)((b >> 40) | 3));
	}
	gt_hash_u64(&h, acc);
	uint32_t values[512];
	for (int i = 0; i < 512; i++)
		values[i] = rnd();
	qsort(values, 512, sizeof(values[0]), compare_u32);
	for (int i = 0; i < 512; i += 7)
		gt_hash_u32(&h, values[i]);
	gt_sum("int-c", &h);
}

void gt_run_integer(void)
{
	static const OpFn arith[] = {op_add, op_add_, op_addo, op_addo_, op_subf, op_subfo_, op_neg, op_nego_, op_mullw, op_mullwo_,
								 op_mulhw, op_mulhwu_, op_divw, op_divwu, op_divwo_, op_divwuo};
	static const OpFn carry[] = {op_addc, op_addco_, op_adde, op_adde_, op_addze, op_addme, op_subfc,
								 op_subfe, op_subfeo_, op_subfze, op_subfme, op_addic, op_addic_, op_subfic};
	static const OpFn logic[] = {op_and, op_and_, op_andc, op_or, op_orc, op_xor_, op_nor, op_nand, op_eqv, op_cntlzw,
								 op_cntlzw_, op_extsb, op_extsh_, op_andi_, op_andis_, op_ori, op_xoris, op_mulli};
	static const OpFn shift[] = {op_slw, op_srw, op_sraw, op_sraw_, op_slw_, op_srawi0, op_srawi1, op_srawi7, op_srawi31,
								 op_rlwinm1, op_rlwinm2, op_rlwinm3, op_rlwinm4, op_rlwinm5, op_rlwimi1, op_rlwimi2,
								 op_rlwimi3, op_rlwnm1, op_rlwnm2};
	run_ops("int-arith", arith, sizeof(arith) / sizeof(arith[0]), 0, 1);
	run_ops("int-carry", carry, sizeof(carry) / sizeof(carry[0]), 1, 0);
	run_ops("int-logic", logic, sizeof(logic) / sizeof(logic[0]), 1, 0);
	run_ops("int-shift", shift, sizeof(shift) / sizeof(shift[0]), 1, 0);
	compare_section();
	divide_edges();
	memory_section();
	c_section();
}
