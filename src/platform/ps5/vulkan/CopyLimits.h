#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - how far a copy may go. A graphic pack changes the size of some of a game's textures and not of others, and
// an image's Vulkan format can have larger texels than the Wii U's: so a copy can be asked for that reaches past an
// image, or writes more than the buffer it goes to was sized for. The PC's GPUs let that pass; on the PS5's it is a
// page fault, which stops the GPU. Copies are therefore cut to what both images have, and a buffer for a copy out of
// an image is sized by what Vulkan writes. Plain C++, no Cemu and no Vulkan header: ps5/tests/copy_limits_test.cpp.

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <unordered_set>

namespace ps5::vulkan
{
	enum class Aspect : uint8_t
	{
		Whole, // a colour image's, or that of a depth image without a stencil
		Depth, // of a depth and stencil image
		Stencil,
	};

	// The bytes and the size of one block of a VkFormat, as a copy between an image and a buffer has them.
	struct TexelBlock
	{
		uint8_t bytes = 0; // 0: not one of Vulkan's first 146 formats
		uint8_t side = 1;  // 4 for a block-compressed format
	};

	constexpr TexelBlock BlockOf(uint32_t vkFormat, Aspect aspect = Aspect::Whole)
	{
		// Vulkan numbers its formats by their layout, so formats of one size stand together: the last one of each run.
		struct Run
		{
			uint8_t last, bytes, side;
		};
		constexpr Run kRuns[] = {
			{0, 0, 1},	  // UNDEFINED
			{1, 1, 1},	  // R4G4
			{8, 2, 1},	  // 4444, 565, 5551
			{15, 1, 1},	  // R8
			{22, 2, 1},	  // R8G8
			{36, 3, 1},	  // R8G8B8, B8G8R8
			{69, 4, 1},	  // four times 8 bits, 2:10:10:10
			{76, 2, 1},	  // R16
			{83, 4, 1},	  // R16G16
			{90, 6, 1},	  // R16G16B16
			{97, 8, 1},	  // R16G16B16A16
			{100, 4, 1},  // R32
			{103, 8, 1},  // R32G32
			{106, 12, 1}, // R32G32B32
			{109, 16, 1}, // R32G32B32A32
			{112, 8, 1},  // R64
			{115, 16, 1}, // R64G64
			{118, 24, 1}, // R64G64B64
			{121, 32, 1}, // R64G64B64A64
			{123, 4, 1},  // B10G11R11, E5B9G9R9
			{124, 2, 1},  // D16
			{126, 4, 1},  // X8_D24, D32
			{127, 1, 1},  // S8
			{128, 2, 1},  // D16_S8: its depth
			{130, 4, 1},  // D24_S8, D32_S8: their depth
			{134, 8, 4},  // BC1
			{138, 16, 4}, // BC2, BC3
			{140, 8, 4},  // BC4
			{146, 16, 4}, // BC5, BC6H, BC7
		};
		if (aspect == Aspect::Stencil)
			return {1, 1};
		for (const Run& run : kRuns)
			if (vkFormat <= run.last)
				return {run.bytes, run.side};
		return {};
	}

	// What a copy of width x height texels to a buffer writes, its rows one after the other.
	constexpr uint64_t BytesOfCopy(TexelBlock block, uint32_t width, uint32_t height)
	{
		const auto blocks = [&](uint32_t texels) { return (uint64_t{texels} + block.side - 1) / block.side; };
		return blocks(width) * blocks(height) * block.bytes;
	}

	// One image of a copy between two, and where the copy starts in it.
	struct CopySide
	{
		int32_t width = 0, height = 0, layers = 0; // the mip's texels, and its layers or its depth; 0: no such mip
		int32_t x = 0, y = 0, layer = 0;
		bool blocks = false; // block-compressed: 4x4 texels are one of an image that isn't
	};

	struct CopyExtent
	{
		int32_t width = 0, height = 0, layers = 0;
		constexpr bool Nothing() const { return width <= 0 || height <= 0 || layers <= 0; }
		constexpr bool operator==(const CopyExtent&) const = default;
	};

	// The part of a copy that both images have. An extent counts in the source's texels, as VkImageCopy's does.
	constexpr CopyExtent FitCopy(const CopySide& source, const CopySide& destination, CopyExtent asked)
	{
		for (const CopySide* side : {&source, &destination})
		{
			if (side->x < 0 || side->y < 0 || side->layer < 0)
				return {};
			const auto room = [&](int32_t size, int32_t start) {
				if (side->blocks) // a compressed mip has whole blocks
					size = (size + 3) / 4 * 4;
				const int32_t left = std::max(size - start, 0);
				if (side->blocks == source.blocks)
					return left;
				return source.blocks ? left * 4 : left / 4;
			};
			asked.width = std::min(asked.width, room(side->width, side->x));
			asked.height = std::min(asked.height, room(side->height, side->y));
			asked.layers = std::min(asked.layers, side->layers - side->layer);
		}
		return asked;
	}

	// For lines worth writing once for each kind of thing: true the first time it is asked about one. Kinds are told
	// apart by a hash of what makes them. For one thread.
	class FirstOfItsKind
	{
	public:
		bool operator()(std::initializer_list<int64_t> kind)
		{
			uint64_t hash = 0x9e3779b97f4a7c15;
			for (const int64_t part : kind)
			{
				hash = (hash ^ static_cast<uint64_t>(part)) * 0xff51afd7ed558ccd;
				hash ^= hash >> 32;
			}
			return m_seen.insert(hash).second;
		}

	private:
		std::unordered_set<uint64_t> m_seen;
	};
}
