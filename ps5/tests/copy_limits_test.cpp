// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The PC's test of vulkan/CopyLimits.h: the size of a texel of each format Cemu uses, what a copy to a buffer writes, and
// that a copy between two images is cut to what both have, against a count of the texels one by one.

#include "vulkan/CopyLimits.h"

#include <cstdio>

using namespace ps5::vulkan;

static int s_checks = 0, s_failed = 0;
#define CHECK(condition, ...)                                 \
	do                                                        \
	{                                                         \
		++s_checks;                                           \
		if (!(condition))                                     \
		{                                                     \
			++s_failed;                                       \
			std::printf("line %d: %s: ", __LINE__, #condition); \
			std::printf(__VA_ARGS__);                         \
			std::printf("\n");                                \
		}                                                     \
	} while (0)

static void Texels()
{
	struct Known
	{
		const char* name;
		uint32_t format, bytes, side;
	};
	const Known known[] = {
		{"R4G4_UNORM_PACK8", 1, 1, 1},
		{"R4G4B4A4_UNORM_PACK16", 2, 2, 1},
		{"R5G6B5_UNORM_PACK16", 4, 2, 1},
		{"A1R5G5B5_UNORM_PACK16", 8, 2, 1},
		{"R8_UNORM", 9, 1, 1},
		{"R8_SRGB", 15, 1, 1},
		{"R8G8_UNORM", 16, 2, 1},
		{"R8G8_SINT", 21, 2, 1},
		{"R8G8B8_UNORM", 23, 3, 1},
		{"R8G8B8A8_UNORM", 37, 4, 1},
		{"R8G8B8A8_SRGB", 43, 4, 1},
		{"B8G8R8A8_UNORM", 44, 4, 1},
		{"A2R10G10B10_UNORM_PACK32", 58, 4, 1},
		{"A2B10G10R10_UNORM_PACK32", 64, 4, 1},
		{"R16_UNORM", 70, 2, 1},
		{"R16_SFLOAT", 76, 2, 1},
		{"R16G16_UNORM", 77, 4, 1},
		{"R16G16_SFLOAT", 83, 4, 1},
		{"R16G16B16A16_UNORM", 91, 8, 1},
		{"R16G16B16A16_SFLOAT", 97, 8, 1},
		{"R32_UINT", 98, 4, 1},
		{"R32_SFLOAT", 100, 4, 1},
		{"R32G32_SFLOAT", 103, 8, 1},
		{"R32G32B32A32_UINT", 107, 16, 1},
		{"R32G32B32A32_SFLOAT", 109, 16, 1},
		{"B10G11R11_UFLOAT_PACK32", 122, 4, 1},
		{"D16_UNORM", 124, 2, 1},
		{"D32_SFLOAT", 126, 4, 1},
		{"S8_UINT", 127, 1, 1},
		{"BC1_RGBA_SRGB_BLOCK", 134, 8, 4},
		{"BC2_UNORM_BLOCK", 135, 16, 4},
		{"BC3_SRGB_BLOCK", 138, 16, 4},
		{"BC4_SNORM_BLOCK", 140, 8, 4},
		{"BC5_UNORM_BLOCK", 141, 16, 4},
		{"BC7_SRGB_BLOCK", 146, 16, 4},
	};
	for (const Known& one : known)
	{
		const TexelBlock block = BlockOf(one.format);
		CHECK(block.bytes == one.bytes && block.side == one.side, "%s: %u bytes, side %u", one.name, block.bytes, block.side);
	}
	CHECK(BlockOf(129, Aspect::Depth).bytes == 4 && BlockOf(129, Aspect::Stencil).bytes == 1, "D24_UNORM_S8_UINT");
	CHECK(BlockOf(130, Aspect::Depth).bytes == 4 && BlockOf(130, Aspect::Stencil).bytes == 1, "D32_SFLOAT_S8_UINT");
	CHECK(BlockOf(0).bytes == 0 && BlockOf(147).bytes == 0 && BlockOf(1000054000).bytes == 0, "formats not known here");

	CHECK(BytesOfCopy(BlockOf(37), 1280, 720) == 1280 * 720 * 4, "a colour image");
	CHECK(BytesOfCopy(BlockOf(133), 1280, 720) == 320 * 180 * 8, "BC1");
	CHECK(BytesOfCopy(BlockOf(133), 5, 1) == 2 * 8, "BC1 in part blocks");
	CHECK(BytesOfCopy(BlockOf(109), 65536, 65536) == uint64_t{16} << 32, "more than 4 GiB");
}

// The slow way: the largest extent whose last texel lies in both images. An uncompressed texel covers a whole block of a
// compressed image, and a compressed image's texels that share a block are one texel of an uncompressed one.
static int32_t Count(bool sourceBlocks, int32_t sourceSize, int32_t sourceAt, bool destinationBlocks, int32_t destinationSize, int32_t destinationAt, int32_t asked)
{
	const auto whole = [](bool blocks, int32_t size) {
		while (blocks && size % 4)
			++size;
		return size;
	};
	const int32_t sourceEnd = whole(sourceBlocks, sourceSize), destinationEnd = whole(destinationBlocks, destinationSize);
	int32_t fits = 0;
	for (int32_t texel = 0; texel < asked; ++texel)
	{
		int32_t to = destinationAt + texel;
		if (sourceBlocks && !destinationBlocks)
			to = destinationAt + texel / 4;
		else if (!sourceBlocks && destinationBlocks)
			to = destinationAt + texel * 4 + 3;
		if (sourceAt + texel >= sourceEnd || to >= destinationEnd)
			break;
		++fits;
	}
	return fits;
}

static void Fits()
{
	const CopySide small{1280, 720, 1, 0, 0, 0, false}, large{2560, 1440, 1, 0, 0, 0, false};
	CHECK((FitCopy(small, small, {1280, 720, 1}) == CopyExtent{1280, 720, 1}), "a copy that fits stays");
	CHECK((FitCopy(small, small, {2560, 1440, 1}) == CopyExtent{1280, 720, 1}), "a graphic pack's size between two images without it");
	CHECK((FitCopy(large, small, {2560, 1440, 1}) == CopyExtent{1280, 720, 1}), "into the smaller image");
	CHECK((FitCopy(small, large, {2560, 1440, 1}) == CopyExtent{1280, 720, 1}), "out of the smaller image");
	CHECK(FitCopy({}, small, {16, 16, 1}).Nothing(), "a mip the image doesn't have");
	CHECK(FitCopy({64, 64, 1, -4, 0, 0, false}, small, {16, 16, 1}).Nothing(), "a start before the image");
	CHECK(FitCopy({64, 64, 1, 64, 0, 0, false}, small, {16, 16, 1}).Nothing(), "a start behind the image");
	CHECK((FitCopy({64, 64, 6, 0, 0, 4, false}, {64, 64, 12, 0, 0, 0, false}, {64, 64, 4}) == CopyExtent{64, 64, 2}), "layers");
	CHECK(FitCopy({64, 64, 6, 0, 0, 6, false}, {64, 64, 12, 0, 0, 0, false}, {64, 64, 1}).Nothing(), "no layer left");
	CHECK((FitCopy({256, 256, 1, 0, 0, 0, true}, {64, 64, 1, 0, 0, 0, false}, {256, 256, 1}) == CopyExtent{256, 256, 1}), "blocks to texels");
	CHECK((FitCopy({64, 64, 1, 0, 0, 0, false}, {256, 256, 1, 0, 0, 0, true}, {64, 64, 1}) == CopyExtent{64, 64, 1}), "texels to blocks");
	CHECK((FitCopy({2, 2, 1, 0, 0, 0, true}, {4, 4, 1, 0, 0, 0, true}, {4, 4, 1}) == CopyExtent{4, 4, 1}), "a small mip is a whole block");

	int wrong = 0, compared = 0;
	for (int kinds = 0; kinds < 4; ++kinds)
		for (int32_t sourceSize = 1; sourceSize <= 20; ++sourceSize)
			for (int32_t destinationSize = 1; destinationSize <= 20; ++destinationSize)
				for (int32_t at = 0; at < 64; ++at)
					for (int32_t asked = 1; asked <= 24; asked += 3)
					{
						const bool sourceBlocks = kinds & 1, destinationBlocks = kinds & 2;
						const int32_t sourceAt = (at & 7) * (sourceBlocks ? 4 : 1), destinationAt = (at >> 3) * (destinationBlocks ? 4 : 1);
						const CopyExtent fits = FitCopy({sourceSize, 9, 1, sourceAt, 0, 0, sourceBlocks}, {destinationSize, 9, 1, destinationAt, 0, 0, destinationBlocks}, {asked, 1, 1});
						++compared;
						wrong += fits.width != Count(sourceBlocks, sourceSize, sourceAt, destinationBlocks, destinationSize, destinationAt, asked);
					}
	CHECK(wrong == 0, "%d of %d widths differ from the count", wrong, compared);
	std::printf("%d widths compared with a count of the texels\n", compared);
}

static void Kinds()
{
	FirstOfItsKind first;
	CHECK(first({1, 2, 3}), "new");
	CHECK(!first({1, 2, 3}), "known");
	CHECK(first({3, 2, 1}) && first({1, 2}) && first({1, 2, 3, 0}) && first({-1}), "others");
}

int main()
{
	Texels();
	Fits();
	Kinds();
	std::printf("copy limits: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed != 0;
}
