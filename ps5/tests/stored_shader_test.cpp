// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The PC's test of shadercache/StoredFetchShader.h: programs as Cemu's fetch shader cache holds them are read, and those
// Cemu's parser would stop the emulator on are told from them. A program is always the last thing on its page, with
// nothing mapped behind it, so that a read past its end ends the test.

#include "Common/precompiled.h"
#include "shadercache/StoredFetchShader.h"

#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>

// FetchShader.cpp's: a size for the formats an attribute can have, 0 for others. Here only which is which matters.
uint32 LatteShaderRecompiler_getAttributeSize(Latte::E_HWFMT format)
{
	return format == Latte::E_HWFMT::HWFMT_32_32_32_FLOAT ? 12 : format == Latte::E_HWFMT::HWFMT_8_8_8_8 ? 4 : 0;
}

using Program = std::vector<uint32>;

static int s_checks = 0, s_failed = 0;

static void Check(const char* what, const Program& program, bool expected, size_t bytes = ~size_t{0})
{
	const size_t page = sysconf(_SC_PAGESIZE), room = (program.size() * 4 / page + 1) * page;
	bytes = std::min(bytes, program.size() * 4);
	auto* map = static_cast<uint8*>(mmap(nullptr, room + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
	mprotect(map + room, page, PROT_NONE);
	uint8* const at = map + room - (bytes + 3) / 4 * 4;
	if (bytes)
		std::memcpy(at, program.data(), bytes);
	const bool read = ps5::shadercache::StoredFetchShader({at, bytes}).CemuCanRead();
	munmap(map, room + page);
	++s_checks;
	if (read != expected)
	{
		++s_failed;
		std::printf("%s: %s, not %s\n", what, read ? "read" : "left out", expected ? "read" : "left out");
	}
}

static constexpr uint32 kFloat3 = static_cast<uint32>(Latte::E_HWFMT::HWFMT_32_32_32_FLOAT);
static constexpr uint32 kByte4 = static_cast<uint32>(Latte::E_HWFMT::HWFMT_8_8_8_8);
static constexpr uint32 kNoFormat = 0;

// One attribute of the GX2 vertex buffer `buffer`: a semantic fetch, four words.
static void Attribute(Program& program, uint32 buffer, uint32 format, uint32 kind = 1)
{
	program.insert(program.end(), {kind | (0xA0 + buffer) << 8, format << 22, 0, 0});
}

// A program as the console's GX2 makes it: a clause of `count` fetches `start` bytes in, a return, then the fetches.
static Program Whole(uint32 count, uint32 start = 16)
{
	return {start / 8, 0x01800000 | ((count - 1) & 7) << 10 | ((count - 1) >> 3) << 19, 0, 0x8a000000};
}

int main()
{
	Check("nothing", {}, true);
	Check("a word", {2}, false);

	for (uint32 count = 1; count <= 16; ++count)
	{
		Program program = Whole(count);
		for (uint32 i = 0; i < count; ++i)
			Attribute(program, i % 3, i % 2 ? kByte4 : kFloat3);
		Check("a whole program", program, true);
		// Cut anywhere in the clause, it names fetches that are not there. Cemu knows a clause by two of the count's
		// bits: with the third one set it goes through the program as through fetches alone, and one cut between
		// two fetches is a shorter one to it.
		const bool asFetches = (count - 1) & 4;
		for (size_t bytes = 16; bytes < program.size() * 4; bytes += 4)
			Check("a whole program, cut", program, asFetches && bytes % 16 == 0, bytes);
	}
	{
		Program program = Whole(2);
		Attribute(program, 0, kFloat3), Attribute(program, 1, kNoFormat);
		Check("a format without a size", program, false);
	}
	{
		Program program = Whole(2);
		Attribute(program, 0, kFloat3), Attribute(program, 1, kFloat3, 0);
		Check("a fetch that is not by semantic", program, false);
	}
	{
		Program program = Whole(1, 0x30 * 8);
		Attribute(program, 0, kFloat3);
		Check("a clause behind the end", program, false);
	}
	Check("nothing the parser knows", {2, 0x8a000000, 0, 0}, true);

	// Older caches hold the fetches alone, with a word pair or a memory fetch between them.
	for (uint32 count = 1; count <= 40; ++count)
	{
		Program program;
		for (uint32 i = 0; i < count; ++i)
			Attribute(program, i % 5, kByte4);
		Check("fetches alone", program, true);
		Check("fetches alone, cut", program, false, program.size() * 4 - 4);
	}
	{
		Program program;
		Attribute(program, 0, kFloat3, 2), Attribute(program, 0, kFloat3);
		Check("a memory fetch, then one", program, true);
		program.insert(program.begin(), 0x20);
		Check("a word of nothing first", program, true);
		Attribute(program, 3, kNoFormat);
		Check("fetches alone, one without a size", program, false);
	}
	{
		Program program;
		for (uint32 i = 0; i < 127; ++i)
			Attribute(program, 4, kFloat3);
		Check("127 attributes of one buffer", program, true);
		Attribute(program, 5, kFloat3);
		Check("127 of one buffer and one of another", program, true);
		Attribute(program, 4, kFloat3);
		Check("128 attributes of one buffer", program, false);
	}

	std::printf("stored fetch shaders: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed != 0;
}
