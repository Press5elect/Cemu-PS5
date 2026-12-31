// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the game's GamePad picture as the encoder takes it (PadEncoder.h).
#include "gamepad/PadEncoder.h"

#include <immintrin.h>

#include <algorithm>
#include <cstring>

namespace ps5::gamepad
{
	namespace
	{
		// BT.601's weights, 16..235 for brightness and 16..240 for colour, in 1/32768
		constexpr int kYr = 8414, kYg = 16519, kYb = 3208;
		constexpr int kUr = -4857, kUg = -9535, kUb = 14392;
		constexpr int kVr = 14392, kVg = -12052, kVb = -2340;

		// A row's brightness, 8 pixels at a time; both are a multiple of 8 long.
		void Brightness(const uint8_t* rgba, uint8_t* y, int width)
		{
			const __m256i bytes = _mm256_set1_epi32(0x00ff00ff);
			const __m256i rb = _mm256_set1_epi32((kYb << 16) | kYr), g = _mm256_set1_epi32(kYg);
			const __m256i base = _mm256_set1_epi32((16 << 15) + (1 << 14));
			for (int x = 0; x < width; x += 8)
			{
				const __m256i pixel = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rgba + x * 4));
				const __m256i sum = _mm256_add_epi32(_mm256_madd_epi16(_mm256_and_si256(pixel, bytes), rb),
													 _mm256_madd_epi16(_mm256_and_si256(_mm256_srli_epi32(pixel, 8), _mm256_set1_epi32(0xff)), g));
				const __m256i value = _mm256_srli_epi32(_mm256_add_epi32(sum, base), 15);
				const __m128i words = _mm_packus_epi32(_mm256_castsi256_si128(value), _mm256_extracti128_si256(value, 1));
				_mm_storel_epi64(reinterpret_cast<__m128i*>(y + x), _mm_packus_epi16(words, words));
			}
		}

		// Two rows' colour: each 2x2 pixels' sum; 16 pixels at a time.
		void Colour(const uint8_t* above, const uint8_t* below, uint8_t* u, uint8_t* v, int width)
		{
			const __m256i bytes = _mm256_set1_epi32(0x00ff00ff);
			const __m256i urb = _mm256_set1_epi32(static_cast<int>((static_cast<uint32_t>(kUb) << 16) | (static_cast<uint32_t>(kUr) & 0xffff)));
			const __m256i ug = _mm256_set1_epi32(kUg & 0xffff);
			const __m256i vrb = _mm256_set1_epi32(static_cast<int>((static_cast<uint32_t>(kVb) << 16) | (static_cast<uint32_t>(kVr) & 0xffff)));
			const __m256i vg = _mm256_set1_epi32(kVg & 0xffff);
			const __m256i base = _mm256_set1_epi32((128 << 17) + (1 << 16));
			for (int x = 0; x < width; x += 16)
			{
				const auto sums = [&](int at, __m256i& rb, __m256i& g) {
					const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(above + (x + at) * 4));
					const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(below + (x + at) * 4));
					rb = _mm256_add_epi16(_mm256_and_si256(a, bytes), _mm256_and_si256(b, bytes));
					g = _mm256_add_epi16(_mm256_and_si256(_mm256_srli_epi32(a, 8), bytes), _mm256_and_si256(_mm256_srli_epi32(b, 8), bytes));
				};
				__m256i rb0, rb1, g0, g1;
				sums(0, rb0, g0);
				sums(8, rb1, g1);
				// neighbours in a row: pixels 0 1 | 2 3 ... of both halves
				const auto pairs = [](__m256i p, __m256i q) {
					const __m256 a = _mm256_castsi256_ps(p), b = _mm256_castsi256_ps(q);
					const __m256i even = _mm256_castps_si256(_mm256_shuffle_ps(a, b, 0x88)), odd = _mm256_castps_si256(_mm256_shuffle_ps(a, b, 0xdd));
					return _mm256_permute4x64_epi64(_mm256_add_epi16(even, odd), 0xd8);
				};
				const __m256i rb = pairs(rb0, rb1), g = pairs(g0, g1); // the alpha beside green meets a weight of 0
				const auto store = [&](__m256i weightsRb, __m256i weightsG, uint8_t* to) {
					const __m256i sum = _mm256_add_epi32(_mm256_add_epi32(_mm256_madd_epi16(rb, weightsRb), _mm256_madd_epi16(g, weightsG)), base);
					const __m256i value = _mm256_srai_epi32(sum, 17);
					const __m128i words = _mm_packs_epi32(_mm256_castsi256_si128(value), _mm256_extracti128_si256(value, 1));
					_mm_storel_epi64(reinterpret_cast<__m128i*>(to + x / 2), _mm_packus_epi16(words, words));
				};
				store(urb, ug, u);
				store(vrb, vg, v);
			}
		}

		// One row of 854 pixels from a picture of another size, between its four nearest.
		void ScaledRow(const uint8_t* rgba, int width, int height, int row, uint8_t* out)
		{
			const auto place = [](int at, int from, int to, int& first, int& part) {
				const int64_t middle = (int64_t{2 * at + 1} * from * 128) / to - 128;
				const int64_t held = std::clamp<int64_t>(middle, 0, int64_t{from - 1} * 256);
				first = static_cast<int>(held >> 8);
				part = static_cast<int>(held & 255);
			};
			int y0, fy;
			place(row, height, kCodedHeight, y0, fy);
			const uint8_t* above = rgba + size_t(y0) * width * 4;
			const uint8_t* below = rgba + size_t(std::min(y0 + 1, height - 1)) * width * 4;
			for (int x = 0; x < kShownWidth; ++x)
			{
				int x0, fx;
				place(x, width, kShownWidth, x0, fx);
				const int x1 = std::min(x0 + 1, width - 1);
				for (int c = 0; c < 4; ++c)
				{
					const int a = above[x0 * 4 + c] * (256 - fx) + above[x1 * 4 + c] * fx;
					const int b = below[x0 * 4 + c] * (256 - fx) + below[x1 * 4 + c] * fx;
					out[x * 4 + c] = static_cast<uint8_t>((a * (256 - fy) + b * fy + 32768) >> 16);
				}
			}
		}
	}

	void PadPicture::Black()
	{
		std::memset(Y(), 16, kLuma);
		std::memset(U(), 128, 2 * kChroma);
	}

	void ToPadPicture(const uint8_t* rgba, int width, int height, PadPicture& picture)
	{
		if (!rgba || width <= 0 || height <= 0)
		{
			picture.Black();
			return;
		}
		alignas(32) uint8_t rows[2][kCodedWidth * 4];
		for (int y = 0; y < kCodedHeight; y += 2)
		{
			for (int i = 0; i < 2; ++i)
			{
				if (width == kShownWidth && height == kCodedHeight)
					std::memcpy(rows[i], rgba + size_t(y + i) * width * 4, size_t{kShownWidth} * 4);
				else
					ScaledRow(rgba, width, height, y + i, rows[i]);
				for (int x = kShownWidth; x < kCodedWidth; ++x)
					std::memcpy(rows[i] + x * 4, rows[i] + (kShownWidth - 1) * 4, 4);
				Brightness(rows[i], picture.Y() + size_t(y + i) * kCodedWidth, kCodedWidth);
			}
			Colour(rows[0], rows[1], picture.U() + size_t(y / 2) * (kCodedWidth / 2), picture.V() + size_t(y / 2) * (kCodedWidth / 2), kCodedWidth);
		}
	}
}
