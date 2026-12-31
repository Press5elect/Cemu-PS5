// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's H.264 encoder (PadEncoder.h). Numbers in comments are ITU-T H.264's clauses.
//
// The transforms work on a "strip": four 4x4 blocks side by side, a row of 16 values in each of four registers. After the
// forward transform register u, lane v of a block is the coefficient of horizontal frequency u and vertical frequency v.
// Colour goes the same way, U's two blocks and then V's.
#include "gamepad/PadEncoder.h"
#include "gamepad/PadCabac.h"

#include <immintrin.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace ps5::gamepad
{
	namespace
	{
		constexpr int kAcross = kCodedWidth / 16, kDown = kCodedHeight / 16, kBlocks = kAcross * kDown;
		constexpr int kChromaWidth = kCodedWidth / 2;
		constexpr int kRowsInChunk = 6;
		constexpr int kSliceQp = 32; // the GamePad's own headers
		static_assert(kDown == kChunks * kRowsInChunk);

		// 8.5.9: by QP % 6, for the positions with both frequencies even, both odd, and the others
		constexpr int kQuant[6][3] = {{13107, 5243, 8066}, {11916, 4660, 7490}, {10082, 4194, 6554}, {9362, 3647, 5825}, {8192, 3355, 5243}, {7282, 2893, 4559}};
		constexpr int kDequant[6][3] = {{10, 16, 13}, {11, 18, 14}, {13, 20, 16}, {14, 23, 18}, {16, 25, 20}, {18, 29, 23}};
		// table 8-15, from 30 on
		constexpr int kChromaQp[22] = {29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};
		constexpr int ChromaQp(int qp) { return qp < 30 ? qp : kChromaQp[qp - 30]; }
		// tables 8-16 and 8-17, from 16 on
		constexpr uint8_t kAlpha[36] = {4, 4, 5, 6, 7, 8, 9, 10, 12, 13, 15, 17, 20, 22, 25, 28, 32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255};
		constexpr uint8_t kBeta[36] = {2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18};
		constexpr uint8_t kTc0[36][3] = {{0, 0, 0}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 1, 1}, {0, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 2}, {1, 1, 2}, {1, 1, 2}, {1, 1, 2}, {1, 2, 3}, {1, 2, 3}, {2, 2, 3}, {2, 2, 4}, {2, 3, 4}, {2, 3, 4}, {3, 3, 5}, {3, 4, 6}, {3, 4, 6}, {4, 5, 7}, {4, 5, 8}, {4, 6, 9}, {5, 7, 10}, {6, 8, 11}, {6, 8, 13}, {7, 10, 14}, {8, 11, 16}, {9, 12, 18}, {10, 13, 20}, {11, 15, 23}, {13, 17, 25}};

		constexpr uint8_t kScanU[16] = {0, 1, 0, 0, 1, 2, 3, 2, 1, 0, 1, 2, 3, 3, 2, 3}; // the zigzag
		constexpr uint8_t kScanV[16] = {0, 0, 1, 2, 1, 0, 0, 1, 2, 3, 3, 2, 1, 2, 3, 3};
		constexpr uint8_t kOrderX[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3}; // the blocks' order in a macroblock
		constexpr uint8_t kOrderY[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

		enum class Kind : uint8_t { None, Inter, Intra4, Intra16 };

		__m256i Pixels(const uint8_t* p) { return _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))); }

		struct Motion
		{
			int16_t x = 0, y = 0;
			bool operator==(const Motion&) const = default;
		};
		constexpr int kFarX = 70 * 4, kFarY = 55 * 4;

		// The reference between its pixels (8.4.2.2.1): itself with a margin, and the places half a pixel to the right, half a
		// pixel down, and both.
		class Between
		{
		public:
			static constexpr int kMargin = 16, kStride = kCodedWidth + 2 * kMargin, kRows = kCodedHeight + 2 * kMargin;
			void Forget() { m_whole = m_half = false; }

			// 16x16 pixels from (x, y), in quarters
			void Get(const PadPicture& picture, int x, int y, uint8_t* to)
			{
				Make(picture, ((x | y) & 3) != 0);
				struct Half { uint8_t plane, right, down; };
				static constexpr Half kFirst[16] = {{0, 0, 0}, {0, 0, 0}, {1, 0, 0}, {1, 0, 0}, {0, 0, 0}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0},
													{2, 0, 0}, {2, 0, 0}, {3, 0, 0}, {3, 0, 0}, {2, 0, 0}, {2, 0, 0}, {3, 0, 0}, {2, 1, 0}};
				static constexpr Half kSecond[16] = {{0, 0, 0}, {1, 0, 0}, {1, 0, 0}, {0, 1, 0}, {2, 0, 0}, {2, 0, 0}, {3, 0, 0}, {2, 1, 0},
													 {2, 0, 0}, {3, 0, 0}, {3, 0, 0}, {2, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 0, 1}, {1, 0, 1}};
				const int which = (y & 3) * 4 + (x & 3);
				const auto at = [&](const Half& h) { return m_planes[h.plane].data() + size_t((y >> 2) + h.down + kMargin) * kStride + (x >> 2) + h.right + kMargin; };
				const uint8_t *a = at(kFirst[which]), *b = at(kSecond[which]);
				for (int row = 0; row < 16; ++row, a += kStride, b += kStride)
					_mm_storeu_si128(reinterpret_cast<__m128i*>(to + row * 16), _mm_avg_epu8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b))));
			}

		private:
			void Make(const PadPicture& picture, bool half)
			{
				if (!m_whole)
				{
					m_whole = true;
					for (auto& plane : m_planes)
						plane.resize(size_t{kStride} * kRows + 32);
					for (int row = 0; row < kRows; ++row)
					{
						const uint8_t* from = picture.Y() + size_t(std::clamp(row - kMargin, 0, kCodedHeight - 1)) * kCodedWidth;
						uint8_t* to = m_planes[0].data() + size_t(row) * kStride;
						std::memset(to, from[0], kMargin);
						std::memcpy(to + kMargin, from, kCodedWidth);
						std::memset(to + kMargin + kCodedWidth, from[kCodedWidth - 1], kMargin);
					}
				}
				if (!half || m_half)
					return;
				m_half = true;
				const auto six = [](__m256i a, __m256i b, __m256i c, __m256i d, __m256i e, __m256i f) {
					const __m256i middle = _mm256_add_epi16(c, d);
					const __m256i four = _mm256_sub_epi16(_mm256_slli_epi16(middle, 2), _mm256_add_epi16(b, e)); // (4 (c + d) - (b + e)) 5 + a + f
					return _mm256_add_epi16(_mm256_add_epi16(a, f), _mm256_add_epi16(four, _mm256_slli_epi16(four, 2)));
				};
				const auto even = [](__m256i sum) { return _mm256_srai_epi16(_mm256_add_epi16(sum, _mm256_set1_epi16(16)), 5); };
				const auto put = [](uint8_t* to, __m256i words) { _mm_storeu_si128(reinterpret_cast<__m128i*>(to), _mm_packus_epi16(_mm256_castsi256_si128(words), _mm256_extracti128_si256(words, 1))); };
				alignas(32) int16_t sums[kStride + 32];
				for (int row = 8; row < kRows - 8; ++row)
				{
					const size_t line = size_t(row) * kStride;
					const uint8_t* g = m_planes[0].data() + line;
					for (int x = 0; x < kStride; x += 16)
					{
						const auto down = [&](int k) { return Pixels(g + ptrdiff_t(k) * kStride + x); };
						const __m256i sum = six(down(-2), down(-1), down(0), down(1), down(2), down(3));
						_mm256_store_si256(reinterpret_cast<__m256i*>(sums + x), sum);
						put(m_planes[2].data() + line + x, even(sum));
					}
					for (int x = 8; x < kStride - 8; x += 16)
					{
						const auto right = [&](int k) { return Pixels(g + x + k); };
						put(m_planes[1].data() + line + x, even(six(right(-2), right(-1), right(0), right(1), right(2), right(3))));
						// both ways: the sums' own sum needs more than 16 bits
						const auto of = [&](int k) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + x + k)); };
						const __m256i ends = _mm256_add_epi16(of(-2), of(3)), near = _mm256_add_epi16(of(-1), of(2)), middle = _mm256_add_epi16(of(0), of(1));
						const __m256i weights = _mm256_set1_epi32(static_cast<int>(0xfffb0001u)), twenty = _mm256_set1_epi32(0x02000014); // 1, -5; 20, 512
						const __m256i one = _mm256_set1_epi16(1);
						const __m256i low = _mm256_add_epi32(_mm256_madd_epi16(_mm256_unpacklo_epi16(ends, near), weights), _mm256_madd_epi16(_mm256_unpacklo_epi16(middle, one), twenty));
						const __m256i high = _mm256_add_epi32(_mm256_madd_epi16(_mm256_unpackhi_epi16(ends, near), weights), _mm256_madd_epi16(_mm256_unpackhi_epi16(middle, one), twenty));
						put(m_planes[3].data() + line + x, _mm256_packs_epi32(_mm256_srai_epi32(low, 10), _mm256_srai_epi32(high, 10)));
					}
				}
			}

			std::array<std::vector<uint8_t>, 4> m_planes;
			bool m_whole = false, m_half = false;
		};

		struct Block
		{
			Kind kind = Kind::None;
			uint8_t cbp = 0;		// 4 bits brightness, then 0..2 for colour
			uint8_t chromaMode = 0; // 0 DC, 1 horizontal, 2 vertical
			uint8_t dc = 0;			// DC blocks with something in them: bit 0 brightness, 1 U, 2 V
			uint8_t qp = kSliceQp;
			uint8_t mode16 = 0;		// 0 vertical, 1 horizontal, 2 DC
			uint8_t chroma = 0;		// AC blocks with something: U's four, V's four
			uint16_t luma = 0;		// 4x4 blocks with something, by row
			uint8_t modes[16] = {}; // Intra4: by row
			Motion mv, coded;		// Inter: in quarters of a pixel; what of it was written
			bool Intra() const { return kind >= Kind::Intra4; }
		};

		struct Strip
		{
			__m256i r[4];
		};

		void Transpose(Strip& s)
		{
			const __m256i a = _mm256_unpacklo_epi16(s.r[0], s.r[1]), b = _mm256_unpackhi_epi16(s.r[0], s.r[1]);
			const __m256i c = _mm256_unpacklo_epi16(s.r[2], s.r[3]), d = _mm256_unpackhi_epi16(s.r[2], s.r[3]);
			const __m256i e = _mm256_unpacklo_epi32(a, c), f = _mm256_unpackhi_epi32(a, c);
			const __m256i g = _mm256_unpacklo_epi32(b, d), h = _mm256_unpackhi_epi32(b, d);
			s.r[0] = _mm256_unpacklo_epi64(e, g);
			s.r[1] = _mm256_unpackhi_epi64(e, g);
			s.r[2] = _mm256_unpacklo_epi64(f, h);
			s.r[3] = _mm256_unpackhi_epi64(f, h);
		}

		void Forward(Strip& s)
		{
			for (int pass = 0; pass < 2; ++pass)
			{
				const __m256i s0 = _mm256_add_epi16(s.r[0], s.r[3]), s1 = _mm256_add_epi16(s.r[1], s.r[2]);
				const __m256i d0 = _mm256_sub_epi16(s.r[0], s.r[3]), d1 = _mm256_sub_epi16(s.r[1], s.r[2]);
				s.r[0] = _mm256_add_epi16(s0, s1);
				s.r[1] = _mm256_add_epi16(_mm256_add_epi16(d0, d0), d1);
				s.r[2] = _mm256_sub_epi16(s0, s1);
				s.r[3] = _mm256_sub_epi16(d0, _mm256_add_epi16(d1, d1));
				if (pass == 0)
					Transpose(s);
			}
		}

		void Inverse(Strip& s) // 8.5.12.2, with its rounding
		{
			for (int pass = 0; pass < 2; ++pass)
			{
				const __m256i e = _mm256_add_epi16(s.r[0], s.r[2]), f = _mm256_sub_epi16(s.r[0], s.r[2]);
				const __m256i g = _mm256_sub_epi16(_mm256_srai_epi16(s.r[1], 1), s.r[3]), h = _mm256_add_epi16(s.r[1], _mm256_srai_epi16(s.r[3], 1));
				s.r[0] = _mm256_add_epi16(e, h);
				s.r[1] = _mm256_add_epi16(f, g);
				s.r[2] = _mm256_sub_epi16(f, g);
				s.r[3] = _mm256_sub_epi16(e, h);
				if (pass == 0)
					Transpose(s);
			}
			const __m256i half = _mm256_set1_epi16(32);
			for (__m256i& r : s.r)
				r = _mm256_srai_epi16(_mm256_add_epi16(r, half), 6);
		}

		// The sum of the Hadamard transform's sizes, halved: of each block, and of all four.
		__m256i Difference4(Strip s)
		{
			for (int pass = 0; pass < 2; ++pass)
			{
				const __m256i a = _mm256_add_epi16(s.r[0], s.r[1]), b = _mm256_sub_epi16(s.r[0], s.r[1]);
				const __m256i c = _mm256_add_epi16(s.r[2], s.r[3]), d = _mm256_sub_epi16(s.r[2], s.r[3]);
				s.r[0] = _mm256_add_epi16(a, c);
				s.r[1] = _mm256_add_epi16(b, d);
				s.r[2] = _mm256_sub_epi16(a, c);
				s.r[3] = _mm256_sub_epi16(b, d);
				if (pass == 0)
					Transpose(s);
			}
			const __m256i sum = _mm256_add_epi16(_mm256_add_epi16(_mm256_abs_epi16(s.r[0]), _mm256_abs_epi16(s.r[1])),
												 _mm256_add_epi16(_mm256_abs_epi16(s.r[2]), _mm256_abs_epi16(s.r[3])));
			const __m256i pairs = _mm256_madd_epi16(sum, _mm256_set1_epi16(1));
			return _mm256_srli_epi64(_mm256_add_epi64(_mm256_and_si256(pairs, _mm256_set1_epi64x(0xffffffff)), _mm256_srli_epi64(pairs, 32)), 1);
		}
		int Sum(__m256i four)
		{
			const __m128i two = _mm_add_epi64(_mm256_castsi256_si128(four), _mm256_extracti128_si256(four, 1));
			return static_cast<int>(_mm_cvtsi128_si64(two) + _mm_extract_epi64(two, 1));
		}

		// What a QP means for quantizing.
		struct Scale
		{
			__m256i quant[2], intra[2], inter[2], dequant[2]; // for even and odd registers
			int dcQuant, dcShift, dcIntra, dcInter, dcDequant, per;
			explicit Scale(int qp)
			{
				per = qp / 6;
				const int* mf = kQuant[qp % 6];
				const int* v = kDequant[qp % 6];
				const auto lanes = [](int first, int second) { return _mm256_set1_epi32(static_cast<int>((static_cast<uint32_t>(second) << 16) | static_cast<uint32_t>(first))); };
				const auto fine = [&](int m) { return (m + (1 << (per - 2 < 0 ? 0 : per - 2))) >> (per - 1); };
				const int m[3] = {fine(mf[0]), fine(mf[1]), fine(mf[2])};
				const auto part = [&](int k, int of) { return 65536 / (m[k] * of); };
				quant[0] = lanes(m[0], m[2]);
				quant[1] = lanes(m[2], m[1]);
				intra[0] = lanes(part(0, 3), part(2, 3));
				intra[1] = lanes(part(2, 3), part(1, 3));
				inter[0] = lanes(part(0, 6), part(2, 6));
				inter[1] = lanes(part(2, 6), part(1, 6));
				dequant[0] = lanes(v[0] << per, v[2] << per);
				dequant[1] = lanes(v[2] << per, v[1] << per);
				dcQuant = mf[0];
				dcShift = 16 + per;
				dcIntra = (1 << dcShift) / 3;
				dcInter = (1 << dcShift) / 6;
				dcDequant = v[0] * 16;
			}
			int Dc(int value, bool forIntra) const
			{
				const int level = (std::abs(value) * dcQuant + (forIntra ? dcIntra : dcInter)) >> dcShift;
				return value < 0 ? -level : level;
			}
		};

		// Bit k: block k of the strip has a level that is not 0.
		int Quantize(Strip& s, const Scale& scale, bool intra)
		{
			__m256i any = _mm256_setzero_si256();
			for (int u = 0; u < 4; ++u)
			{
				const __m256i size = _mm256_add_epi16(_mm256_abs_epi16(s.r[u]), intra ? scale.intra[u & 1] : scale.inter[u & 1]);
				const __m256i level = _mm256_mulhi_epu16(size, scale.quant[u & 1]);
				s.r[u] = _mm256_sign_epi16(level, s.r[u]);
				any = _mm256_or_si256(any, level);
			}
			return ~_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(any, _mm256_setzero_si256()))) & 15;
		}
		void Dequantize(Strip& s, const Scale& scale)
		{
			for (int u = 0; u < 4; ++u)
				s.r[u] = _mm256_mullo_epi16(s.r[u], scale.dequant[u & 1]);
		}

		__m128i Rebuilt(__m256i prediction, __m256i rest)
		{
			const __m256i sum = _mm256_add_epi16(prediction, rest);
			return _mm_packus_epi16(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
		}

		// A strip's coefficients where they can be read one by one.
		struct Levels
		{
			alignas(32) int16_t at[4][16];
			void Keep(const Strip& s)
			{
				for (int u = 0; u < 4; ++u)
					_mm256_store_si256(reinterpret_cast<__m256i*>(at[u]), s.r[u]);
			}
		};

		// 8.3.1.2: the nine 4x4 predictions, as four rows of 4 pixels. The edge is L3 L2 L1 L0 corner T0..T7, with its
		// ends repeated once.
		void Predict4(const uint8_t edge[16], bool left, bool top, uint32_t out[9][4])
		{
			const __m128i e = _mm_loadu_si128(reinterpret_cast<const __m128i*>(edge)); // e[0] is the repeated L3
			const __m128i after = _mm_srli_si128(e, 1), before = _mm_slli_si128(e, 1);
			alignas(16) uint8_t two[16], three[16]; // two[i]: of i and i+1; three[i]: around i
			_mm_store_si128(reinterpret_cast<__m128i*>(two), _mm_avg_epu8(e, after));
			const __m128i odd = _mm_and_si128(_mm_xor_si128(before, after), _mm_set1_epi8(1));
			_mm_store_si128(reinterpret_cast<__m128i*>(three), _mm_avg_epu8(e, _mm_sub_epi8(_mm_avg_epu8(before, after), odd)));
			const auto row = [](const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; };
			const auto put = [&](int mode, int y, uint8_t a, uint8_t b, uint8_t c, uint8_t d) { out[mode][y] = a | (uint32_t{b} << 8) | (uint32_t{c} << 16) | (uint32_t{d} << 24); };
			int sum = 0;
			for (int i = 0; i < 4; ++i)
				sum += (left ? edge[1 + i] : 0) + (top ? edge[6 + i] : 0);
			const uint32_t dc = left && top ? (sum + 4) >> 3 : left || top ? (sum + 2) >> 2 : 128;
			const uint8_t z[10] = {two[1], three[2], two[2], three[3], two[3], three[4], two[4], three[5], three[6], three[7]};
			const uint8_t h[10] = {two[3], three[3], two[2], three[2], two[1], three[1], edge[1], edge[1], edge[1], edge[1]};
			for (int y = 0; y < 4; ++y)
			{
				out[0][y] = row(edge + 6);
				out[1][y] = edge[4 - y] * 0x01010101u;
				out[2][y] = dc * 0x01010101u;
				out[3][y] = row(three + 7 + y);
				out[4][y] = row(three + 5 - y);
				out[6][y] = row(z + 6 - 2 * y);
				out[8][y] = row(h + 2 * y > h + 6 ? h + 6 : h + 2 * y);
			}
			out[5][0] = row(two + 5);
			out[5][1] = row(three + 5);
			put(5, 2, three[4], two[5], two[6], two[7]);
			put(5, 3, three[3], three[5], three[6], three[7]);
			out[7][0] = row(two + 6);
			out[7][1] = row(three + 7);
			out[7][2] = row(two + 7);
			out[7][3] = row(three + 8);
		}

		// 8.7.2: one edge of 16 places; p[3] p[2] p[1] p[0] | q[0] ... Strengths 0..4, all 4 or none.
		struct Edge
		{
			__m256i p[4], q[4];
		};
		bool Smooth(Edge& e, const uint8_t strength[16], int indexA, bool luma)
		{
			if (indexA < 16)
				return false;
			const int alpha = kAlpha[indexA - 16], beta = kBeta[indexA - 16];
			const auto far = [](__m256i a, __m256i b) { return _mm256_abs_epi16(_mm256_sub_epi16(a, b)); };
			const auto less = [](__m256i a, int b) { return _mm256_cmpgt_epi16(_mm256_set1_epi16(static_cast<short>(b)), a); };
			const __m256i strong = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(strength)));
			const __m256i step = far(e.p[0], e.q[0]);
			const __m256i use = _mm256_and_si256(_mm256_and_si256(less(step, alpha), _mm256_cmpgt_epi16(strong, _mm256_setzero_si256())),
												 _mm256_and_si256(less(far(e.p[1], e.p[0]), beta), less(far(e.q[1], e.q[0]), beta)));
			if (_mm256_testz_si256(use, use))
				return false;
			const auto pick = [](__m256i old, __m256i now, __m256i where) { return _mm256_blendv_epi8(old, now, where); };
			const auto add = [](auto... v) { __m256i sum = _mm256_setzero_si256(); ((sum = _mm256_add_epi16(sum, v)), ...); return sum; };
			const __m256i two = _mm256_set1_epi16(2), four = _mm256_set1_epi16(4), one = _mm256_set1_epi16(1);
			const __m256i nearP = less(far(e.p[2], e.p[0]), beta), nearQ = less(far(e.q[2], e.q[0]), beta);
			const __m256i p0 = e.p[0], p1 = e.p[1], q0 = e.q[0], q1 = e.q[1];
			if (strength[0] == 4)
			{
				const __m256i weakP = _mm256_srli_epi16(add(p1, p1, p0, q1, two), 2), weakQ = _mm256_srli_epi16(add(q1, q1, q0, p1, two), 2);
				if (!luma)
				{
					e.p[0] = pick(p0, weakP, use);
					e.q[0] = pick(q0, weakQ, use);
					return true;
				}
				const __m256i flat = _mm256_and_si256(use, less(step, (alpha >> 2) + 2));
				const auto side = [&](__m256i* a, const __m256i& b0, const __m256i& b1, __m256i close, __m256i weak) {
					const __m256i a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
					const __m256i full = _mm256_and_si256(flat, close);
					const __m256i s = add(a2, a1, a0, b0);
					a[0] = pick(pick(a0, weak, use), _mm256_srli_epi16(add(a2, a1, a1, a0, a0, b0, b0, b1, four), 3), full);
					a[1] = pick(a1, _mm256_srli_epi16(add(s, two), 2), full);
					a[2] = pick(a2, _mm256_srli_epi16(add(a3, a3, a2, a2, s, four), 3), full);
				};
				side(e.p, q0, q1, nearP, weakP);
				side(e.q, p0, p1, nearQ, weakQ);
				return true;
			}
			alignas(32) int16_t limits[16];
			for (int i = 0; i < 16; ++i)
				limits[i] = strength[i] ? kTc0[indexA - 16][strength[i] - 1] : 0;
			const __m256i tc0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(limits));
			const auto held = [](__m256i v, __m256i most) { return _mm256_max_epi16(_mm256_min_epi16(v, most), _mm256_sub_epi16(_mm256_setzero_si256(), most)); };
			__m256i tc = _mm256_add_epi16(tc0, one);
			if (luma)
			{
				tc = _mm256_sub_epi16(_mm256_sub_epi16(tc0, nearP), nearQ);
				const __m256i middle = _mm256_avg_epu16(p0, q0);
				const auto second = [&](__m256i a1, __m256i a2, __m256i close) {
					const __m256i change = held(_mm256_srai_epi16(_mm256_sub_epi16(_mm256_add_epi16(a2, middle), _mm256_add_epi16(a1, a1)), 1), tc0);
					return pick(a1, _mm256_add_epi16(a1, change), _mm256_and_si256(use, close));
				};
				e.p[1] = second(p1, e.p[2], nearP);
				e.q[1] = second(q1, e.q[2], nearQ);
			}
			const __m256i change = held(_mm256_srai_epi16(add(_mm256_slli_epi16(_mm256_sub_epi16(q0, p0), 2), _mm256_sub_epi16(p1, q1), four), 3), tc);
			const __m256i zero = _mm256_setzero_si256(), most = _mm256_set1_epi16(255);
			e.p[0] = pick(p0, _mm256_max_epi16(zero, _mm256_min_epi16(most, _mm256_add_epi16(p0, change))), use);
			e.q[0] = pick(q0, _mm256_max_epi16(zero, _mm256_min_epi16(most, _mm256_sub_epi16(q0, change))), use);
			return true;
		}

		__m128i Bytes(__m256i words) { return _mm_packus_epi16(_mm256_castsi256_si128(words), _mm256_extracti128_si256(words, 1)); }

		// 16 rows of 8 pixels to 8 registers of 16 and back.
		void TurnIn(uint8_t* const rows[16], __m128i columns[8])
		{
			__m128i a[8], b[8], c[8];
			for (int i = 0; i < 8; ++i)
				a[i] = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(rows[i])), _mm_loadl_epi64(reinterpret_cast<const __m128i*>(rows[i + 8])));
			for (int i = 0; i < 4; ++i)
			{
				b[i * 2] = _mm_unpacklo_epi8(a[i], a[i + 4]);
				b[i * 2 + 1] = _mm_unpackhi_epi8(a[i], a[i + 4]);
			}
			// b[0], b[1]: rows 0 4 8 12; b[2], b[3]: rows 1 5 9 13; ...
			for (int k = 0; k < 2; ++k)
			{
				c[k * 4] = _mm_unpacklo_epi8(b[k], b[4 + k]);
				c[k * 4 + 1] = _mm_unpackhi_epi8(b[k], b[4 + k]);
				c[k * 4 + 2] = _mm_unpacklo_epi8(b[2 + k], b[6 + k]);
				c[k * 4 + 3] = _mm_unpackhi_epi8(b[2 + k], b[6 + k]);
			}
			for (int k = 0; k < 2; ++k)
				for (int i = 0; i < 2; ++i)
				{
					columns[k * 4 + i * 2] = _mm_unpacklo_epi8(c[k * 4 + i], c[k * 4 + 2 + i]);
					columns[k * 4 + i * 2 + 1] = _mm_unpackhi_epi8(c[k * 4 + i], c[k * 4 + 2 + i]);
				}
		}
		void TurnOut(const __m128i columns[8], uint8_t* const rows[16])
		{
			__m128i a[8], b[8], c[8];
			for (int i = 0; i < 4; ++i)
			{
				a[i] = _mm_unpacklo_epi8(columns[i * 2], columns[i * 2 + 1]);
				a[i + 4] = _mm_unpackhi_epi8(columns[i * 2], columns[i * 2 + 1]);
			}
			for (int h = 0; h < 2; ++h)
			{
				b[h * 4] = _mm_unpacklo_epi16(a[h * 4], a[h * 4 + 1]);
				b[h * 4 + 1] = _mm_unpackhi_epi16(a[h * 4], a[h * 4 + 1]);
				b[h * 4 + 2] = _mm_unpacklo_epi16(a[h * 4 + 2], a[h * 4 + 3]);
				b[h * 4 + 3] = _mm_unpackhi_epi16(a[h * 4 + 2], a[h * 4 + 3]);
				c[h * 4] = _mm_unpacklo_epi32(b[h * 4], b[h * 4 + 2]);
				c[h * 4 + 1] = _mm_unpackhi_epi32(b[h * 4], b[h * 4 + 2]);
				c[h * 4 + 2] = _mm_unpacklo_epi32(b[h * 4 + 1], b[h * 4 + 3]);
				c[h * 4 + 3] = _mm_unpackhi_epi32(b[h * 4 + 1], b[h * 4 + 3]);
			}
			for (int i = 0; i < 8; ++i)
			{
				_mm_storel_epi64(reinterpret_cast<__m128i*>(rows[i * 2]), c[i]);
				_mm_storeh_pd(reinterpret_cast<double*>(rows[i * 2 + 1]), _mm_castsi128_pd(c[i]));
			}
		}
	}

	struct PadEncoder::State
	{
		explicit State(const Options& o) : options(o), still(o.stillQp ? o.stillQp : o.qp), sharp(Scales(still))
		{
			source.Black();
			before.Black();
			shown.Black();
			reference.Black();
		}

		Options options;
		int still;
		static std::pair<Scale, Scale> Scales(int qp) { return {Scale(qp), Scale(ChromaQp(qp))}; }
		std::pair<Scale, Scale> sharp;
		PadPicture source, before; // before: the picture encoded last, as it came
		PadPicture shown, reference;
		Between between;
		std::array<Motion, kBlocks> moved{}; // where each macroblock was found last, whether or not it was used
		alignas(32) uint8_t predicted[256];	 // the macroblock at hand, from there
		std::array<Block, kBlocks> blocks;
		cabac::Writer writer;

		// the macroblock at hand
		int x = 0, y = 0, qp = kSliceQp, lambda = 1;
		const Scale *luma = nullptr, *chroma = nullptr;
		Block* b = nullptr;
		const Block *left = nullptr, *above = nullptr; // null outside the picture
		Levels strips[4], colour[2];
		int16_t dcLevels[16], chromaDc[2][4];
		int lastQp = kSliceQp;
		bool lastChanged = false;

		// ----- how big the picture gets (SetMost)

		static constexpr int kMostQp = 40;
		std::array<size_t, 2> mostBytes{};					// of a predicted picture, of an IDR
		int64_t mostUs = 0; // SetTime
		bool hurried = false; // the rows so far took longer than their share of it
		int fineQp = 0, finestQp = kSliceQp;				// SetFine; the last predicted picture's least QP
		size_t fineBytes = 0;
		std::array<std::array<double, kDown>, 2> weight{}; // what each row of the last such picture took, as if at QP 0
		int rowQp = kSliceQp;
		std::pair<Scale, Scale> rowScales = Scales(kSliceQp);

		// The bytes halve with every six steps of the QP, near enough.
		static double At(double weight, int qp) { return weight * std::exp2(-qp / 6.0); }
		void ChooseRowQp(bool idr, size_t used)
		{
			int next = options.qp;
			const double fine = !idr && fineQp && fineQp < next ? static_cast<double>(fineBytes) : 0;
			if (const double most = static_cast<double>(mostBytes[idr]); most > 0)
			{
				const auto& last = weight[idr];
				double before = 0, now = 0, rest = 0;
				for (int row = 0; row < kDown; ++row)
				{
					(row < y ? before : rest) += last[size_t(row)];
					now += row < y ? current[size_t(row)] : 0;
				}
				// The rest is as the last picture's was; when this one is another so far, as much as what it has shown; and the
				// rows that nothing is known of are as the ones above them.
				if (y > 0)
				{
					const double alike = before > 0 ? std::clamp(now / before, 0.5, 8.0) : 1;
					rest = std::max(rest * alike, before > 0 && now < before * 2 ? 0 : now / y * (kDown - y));
				}
				if (fine > 0)
				{
					// Not at once: a finer QP writes again what stands still.
					next = std::min(next, std::max(fineQp, finestQp - 1));
					while (next < options.qp && At(rest, next) > fine * 0.9 - static_cast<double>(used))
						++next;
				}
				const double room = std::max(most * 0.9 - static_cast<double>(used), most * 0.02);
				while (next < kMostQp && At(rest, next) > room)
					++next;
				if (y > 0) // no hard edges between rows, except where it must be
					next = std::max(next, rowQp - 2);
			}
			if (next != rowQp)
			{
				rowQp = next;
				rowScales = Scales(next);
			}
		}
		std::array<double, kDown> current{};

		bool Usable(const Block* n) const { return n && n->Intra(); } // constrained intra prediction

		// ----- brightness

		// 8.4.1.3: what the vector is expected to be.
		Motion Expected() const
		{
			const Block* right = above ? x + 1 < kAcross ? above + 1 : left ? above - 1 : nullptr : nullptr;
			if (!above && !right)
				return left && !left->Intra() ? left->mv : Motion{};
			const Block* from[3] = {left, above, right};
			Motion v[3];
			int count = 0, only = 0;
			for (int i = 0; i < 3; ++i)
				if (from[i] && !from[i]->Intra())
				{
					v[i] = from[i]->mv;
					++count;
					only = i;
				}
			if (count == 1)
				return v[only];
			const auto middle = [](int a, int b, int c) { return static_cast<int16_t>(std::max(std::min(a, b), std::min(std::max(a, b), c))); };
			return {middle(v[0].x, v[1].x, v[2].x), middle(v[0].y, v[1].y, v[2].y)};
		}
		bool Allowed(int mx, int my) const
		{
			return std::abs(mx) <= kFarX && std::abs(my) <= kFarY && x * 64 + mx >= 0 && y * 64 + my >= 0 && x * 64 + mx <= (kCodedWidth - 16) * 4 && y * 64 + my <= (kCodedHeight - 16) * 4;
		}
		int PriceOf(int mx, int my) const // of writing it
		{
			const auto bits = [](int d) { return d ? 2 * (32 - __builtin_clz(static_cast<unsigned>(std::abs(d)))) + 1 : 1; };
			return (bits(mx - expected.x) + bits(my - expected.y)) * lambda / 2;
		}
		Motion expected;

		// Takes the vector: its pixels in `predicted`, its cost.
		int CostAt(Motion v, uint8_t* to)
		{
			const uint8_t* s = source.Y() + size_t(y * 16) * kCodedWidth + x * 16;
			if (v == Motion{})
				for (int row = 0; row < 16; ++row)
					std::memcpy(to + row * 16, reference.Y() + size_t(y * 16 + row) * kCodedWidth + x * 16, 16);
			else
				between.Get(reference, x * 64 + v.x, y * 64 + v.y, to);
			return CostOf(s, [&](int row) { return Pixels(to + row * 16); }) + PriceOf(v.x, v.y);
		}
		// Where the macroblock was in the picture before; its pixels are in `predicted` then. The cost.
		int FindMotion(bool still)
		{
			expected = Expected();
			b->mv = {};
			int best = CostAt({}, predicted);
			Motion& known = moved[size_t(y * kAcross + x)];
			if (still || best <= 24 * lambda)
			{
				known = {};
				return best;
			}
			// whole pixels: from the best of what is around it and what it was, along the slope
			const uint8_t* s = source.Y() + size_t(y * 16) * kCodedWidth + x * 16;
			const uint8_t* r = reference.Y() + size_t(y * 16) * kCodedWidth + x * 16;
			const auto far = [&](int px, int py) {
				const uint8_t* from = r + ptrdiff_t(py) * kCodedWidth + px;
				__m256i sum = _mm256_setzero_si256();
				for (int row = 0; row < 16; row += 2)
				{
					const auto two = [&](const uint8_t* p) { return _mm256_loadu2_m128i(reinterpret_cast<const __m128i*>(p + kCodedWidth), reinterpret_cast<const __m128i*>(p)); };
					sum = _mm256_add_epi64(sum, _mm256_sad_epu8(two(s + size_t(row) * kCodedWidth), two(from + size_t(row) * kCodedWidth)));
				}
				return Sum(sum) + PriceOf(px * 4, py * 4);
			};
			int least = far(0, 0), px = 0, py = 0;
			const auto look = [&](int qx, int qy) {
				if ((qx == px && qy == py) || !Allowed(qx * 4, qy * 4))
					return false;
				const int cost = far(qx, qy);
				if (cost >= least)
					return false;
				least = cost;
				px = qx;
				py = qy;
				return true;
			};
			const auto from = [&](Motion v) { (void)look((v.x + 2) >> 2, (v.y + 2) >> 2); };
			from(expected);
			from(known);
			if (left)
				from(moved[size_t(y * kAcross + x - 1)]);
			if (above)
			{
				from(moved[size_t((y - 1) * kAcross + x)]);
				if (x + 1 < kAcross)
					from(moved[size_t((y - 1) * kAcross + x + 1)]);
			}
			if (x + 1 < kAcross)
				from(moved[size_t(y * kAcross + x + 1)]);
			if (y + 1 < kDown)
				from(moved[size_t((y + 1) * kAcross + x)]);
			if (!hurried && least > 40 * 16 / 4 * lambda) // nothing near: a wide look around
				for (int reach = 4; reach <= 32; reach *= 2)
				{
					const int cx = px, cy = py;
					for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}})
						(void)look(cx + dx * reach, cy + dy * reach);
				}
			for (int step = 0; step < 24; ++step)
			{
				const int cx = px, cy = py;
				for (const auto [dx, dy] : {std::pair{2, 0}, {-2, 0}, {1, 2}, {-1, 2}, {1, -2}, {-1, -2}})
					(void)look(cx + dx, cy + dy);
				if (px == cx && py == cy)
					break;
			}
			{
				const int cx = px, cy = py;
				for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}})
					(void)look(cx + dx, cy + dy);
			}
			// then halves and quarters, as they will be coded
			alignas(32) uint8_t other[256];
			const auto take = [&](int mx, int my) {
				const Motion v{static_cast<int16_t>(mx), static_cast<int16_t>(my)};
				if (v == b->mv || !Allowed(mx, my))
					return;
				const int cost = CostAt(v, other);
				if (cost >= best)
					return;
				best = cost;
				b->mv = v;
				std::memcpy(predicted, other, sizeof(predicted));
			};
			take(px * 4, py * 4);
			take(expected.x, expected.y);
			for (const int step : {2, 1})
				for (int again = 0; again < (hurried ? step - 1 : 2); ++again)
				{
					const Motion c = b->mv;
					take(c.x + step, c.y);
					take(c.x - step, c.y);
					take(b->mv.x, c.y + step);
					take(b->mv.x, c.y - step);
					if (b->mv == c)
						break;
				}
			known = b->mv;
			return best;
		}
		static int CostOf(const uint8_t* s, auto prediction)
		{
			int cost = 0;
			for (int row = 0; row < 16; row += 4)
			{
				Strip d;
				for (int i = 0; i < 4; ++i)
					d.r[i] = _mm256_sub_epi16(Pixels(s + size_t(row + i) * kCodedWidth), prediction(row + i));
				cost += Sum(Difference4(d));
			}
			return cost;
		}

		__m256i Predicted16(int mode, int row, const uint8_t* to, int dc) const
		{
			if (mode == 0)
				return Pixels(to - kCodedWidth);
			return _mm256_set1_epi16(static_cast<short>(mode == 1 ? to[ptrdiff_t(row) * kCodedWidth - 1] : dc));
		}
		int Dc16(const uint8_t* to) const
		{
			const bool l = Usable(left), t = Usable(above);
			int sum = 0;
			for (int i = 0; i < 16; ++i)
				sum += (l ? to[ptrdiff_t(i) * kCodedWidth - 1] : 0) + (t ? to[i - kCodedWidth] : 0);
			return l && t ? (sum + 16) >> 5 : l || t ? (sum + 8) >> 4 : 128;
		}
		int CostIntra16(uint8_t& best)
		{
			const uint8_t* s = source.Y() + size_t(y * 16) * kCodedWidth + x * 16;
			const uint8_t* to = shown.Y() + size_t(y * 16) * kCodedWidth + x * 16;
			const int dc = Dc16(to);
			int least = INT32_MAX;
			for (int mode = 2; mode >= 0; --mode)
			{
				if ((mode == 0 && !Usable(above)) || (mode == 1 && !Usable(left)))
					continue;
				const int cost = CostOf(s, [&](int row) { return Predicted16(mode, row, to, dc); });
				if (cost < least)
				{
					least = cost;
					best = static_cast<uint8_t>(mode);
				}
			}
			return least + 6 * lambda;
		}

		// The macroblock's four strips: rest, levels, and the rebuilt pixels.
		void CodeInter()
		{
			const size_t at = size_t(y * 16) * kCodedWidth + x * 16;
			const uint8_t* s = source.Y() + at;
			uint8_t* to = shown.Y() + at;
			b->luma = 0;
			for (int k = 0; k < 4; ++k)
			{
				Strip d, p;
				for (int i = 0; i < 4; ++i)
				{
					p.r[i] = Pixels(predicted + (k * 4 + i) * 16);
					d.r[i] = _mm256_sub_epi16(Pixels(s + size_t(k * 4 + i) * kCodedWidth), p.r[i]);
				}
				Forward(d);
				const int some = Quantize(d, *luma, false);
				b->luma |= static_cast<uint16_t>(some << (k * 4));
				if (some)
				{
					strips[k].Keep(d);
					Dequantize(d, *luma);
					Inverse(d);
				}
				else
					d = {};
				for (int i = 0; i < 4; ++i)
					_mm_storeu_si128(reinterpret_cast<__m128i*>(to + size_t(k * 4 + i) * kCodedWidth), Rebuilt(p.r[i], d.r[i]));
			}
			SetLumaCbp();
		}
		void SetLumaCbp()
		{
			const uint16_t n = b->luma;
			b->cbp = static_cast<uint8_t>((n & 0x0033 ? 1 : 0) | (n & 0x00cc ? 2 : 0) | (n & 0x3300 ? 4 : 0) | (n & 0xcc00 ? 8 : 0));
		}

		void CodeIntra16()
		{
			const size_t at = size_t(y * 16) * kCodedWidth + x * 16;
			const uint8_t* s = source.Y() + at;
			uint8_t* to = shown.Y() + at;
			const int dc = Dc16(to);
			Strip p[4], d[4];
			int coefficients[16];
			b->luma = 0;
			const __m256i noDc = _mm256_set1_epi64x(static_cast<long long>(0xffffffffffff0000ull));
			for (int k = 0; k < 4; ++k)
			{
				for (int i = 0; i < 4; ++i)
				{
					p[k].r[i] = Predicted16(b->mode16, k * 4 + i, to, dc);
					d[k].r[i] = _mm256_sub_epi16(Pixels(s + size_t(k * 4 + i) * kCodedWidth), p[k].r[i]);
				}
				Forward(d[k]);
				alignas(32) int16_t first[16];
				_mm256_store_si256(reinterpret_cast<__m256i*>(first), d[k].r[0]);
				for (int i = 0; i < 4; ++i)
					coefficients[k * 4 + i] = first[i * 4];
				d[k].r[0] = _mm256_and_si256(d[k].r[0], noDc);
				b->luma |= static_cast<uint16_t>(Quantize(d[k], *luma, true) << (k * 4));
				strips[k].Keep(d[k]);
			}
			b->cbp = b->luma ? 15 : 0;
			// the sixteen DCs' own transform (8.5.10), here and back
			const auto hadamard = [](int v[16]) {
				for (int pass = 0; pass < 2; ++pass)
				{
					const int step = pass ? 1 : 4, next = pass ? 4 : 1;
					for (int i = 0; i < 4; ++i)
					{
						int* c = v + i * next;
						const int s0 = c[0] + c[step], s1 = c[2 * step] + c[3 * step], d0 = c[0] - c[step], d1 = c[2 * step] - c[3 * step];
						c[0] = s0 + s1;
						c[step] = s0 - s1;
						c[2 * step] = d0 - d1;
						c[3 * step] = d0 + d1;
					}
				}
			};
			hadamard(coefficients);
			b->dc = 0;
			for (int i = 0; i < 16; ++i)
			{
				coefficients[i] = luma->Dc((coefficients[i] + (coefficients[i] >= 0 ? 1 : 0)) / 2, true);
				b->dc |= coefficients[i] != 0;
			}
			for (int i = 0; i < 16; ++i)
				dcLevels[i] = static_cast<int16_t>(coefficients[kScanV[i] * 4 + kScanU[i]]);
			if (b->dc)
				hadamard(coefficients);
			for (int k = 0; k < 4; ++k)
			{
				Dequantize(d[k], *luma);
				alignas(32) int16_t first[16];
				_mm256_store_si256(reinterpret_cast<__m256i*>(first), d[k].r[0]);
				for (int i = 0; i < 4; ++i)
				{
					const int v = coefficients[k * 4 + i] * luma->dcDequant;
					first[i * 4] = static_cast<int16_t>(luma->per >= 6 ? v << (luma->per - 6) : (v + (1 << (5 - luma->per))) >> (6 - luma->per));
				}
				d[k].r[0] = _mm256_load_si256(reinterpret_cast<const __m256i*>(first));
				Inverse(d[k]);
				for (int i = 0; i < 4; ++i)
					_mm_storeu_si128(reinterpret_cast<__m128i*>(to + size_t(k * 4 + i) * kCodedWidth), Rebuilt(p[k].r[i], d[k].r[i]));
			}
		}

		// 8.3.1.1: what the mode of the 4x4 block at (i, j) is expected to be.
		int ExpectedMode(int i, int j) const
		{
			const auto of = [&](const Block* n, int at) { return !Usable(n) ? -1 : n->kind == Kind::Intra4 ? n->modes[at] : 2; };
			const int a = i > 0 ? b->modes[j * 4 + i - 1] : of(left, j * 4 + 3);
			const int t = j > 0 ? b->modes[(j - 1) * 4 + i] : of(above, 12 + i);
			return a < 0 || t < 0 ? 2 : std::min(a, t);
		}

		// Chooses, codes and rebuilds all sixteen; its cost, or INT32_MAX once it is above `most`.
		int CodeIntra4(int most)
		{
			const bool l = Usable(left), t = Usable(above);
			const bool corner = x > 0 && y > 0 && blocks[(y - 1) * kAcross + x - 1].Intra();
			const bool right = y > 0 && x + 1 < kAcross && blocks[(y - 1) * kAcross + x + 1].Intra();
			constexpr uint16_t kHasRight = 0b0101'0111'0101'1111; // by row: the blocks above right come earlier
			int cost = 24 * lambda / 4;
			b->luma = 0;
			for (int n = 0; n < 16; ++n)
			{
				const int i = kOrderX[n], j = kOrderY[n];
				const size_t at = size_t(y * 16 + j * 4) * kCodedWidth + x * 16 + i * 4;
				const uint8_t* s = source.Y() + at;
				uint8_t* to = shown.Y() + at;
				const bool hasL = i > 0 || l, hasT = j > 0 || t;
				const bool hasC = i > 0 ? hasT : j > 0 ? l : corner;
				const bool hasR = j == 0 ? (i < 3 ? t : right) : (kHasRight >> (j * 4 + i)) & 1;
				alignas(16) uint8_t edge[16];
				std::memset(edge, 128, sizeof(edge));
				if (hasL)
					for (int k = 0; k < 4; ++k)
						edge[4 - k] = to[ptrdiff_t(k) * kCodedWidth - 1];
				edge[0] = edge[1];
				if (hasC)
					edge[5] = to[-kCodedWidth - 1];
				if (hasT)
				{
					std::memcpy(edge + 6, to - kCodedWidth, 4);
					if (hasR)
						std::memcpy(edge + 10, to - kCodedWidth + 4, 4);
					else
						std::memset(edge + 10, edge[9], 4);
				}
				edge[14] = edge[13];
				edge[15] = edge[13];
				uint32_t p[12][4];
				Predict4(edge, hasL, hasT, p);
				const bool all = hasL && hasT && hasC;
				const uint32_t allowed = 0b000000100u | (hasT ? 0b010001001u : 0) | (hasL ? 0b100000010u : 0) | (all ? 0b001110000u : 0);
				__m256i want[4];
				for (int k = 0; k < 4; ++k)
				{
					uint32_t row;
					std::memcpy(&row, s + size_t(k) * kCodedWidth, 4);
					want[k] = _mm256_cvtepu8_epi16(_mm_set1_epi32(static_cast<int>(row)));
				}
				const int expected = ExpectedMode(i, j);
				int best = 2, least = INT32_MAX;
				for (int group = 0; group < 12; group += 4)
				{
					if (!((allowed >> group) & 15))
						continue;
					Strip d;
					for (int k = 0; k < 4; ++k)
					{
						const auto row = [&](int mode) { return static_cast<int>(p[mode < 9 ? mode : 2][k]); };
						d.r[k] = _mm256_sub_epi16(want[k], _mm256_cvtepu8_epi16(_mm_setr_epi32(row(group), row(group + 1), row(group + 2), row(group + 3))));
					}
					alignas(32) int64_t costs[4];
					_mm256_store_si256(reinterpret_cast<__m256i*>(costs), Difference4(d));
					for (int k = 0; k < 4; ++k)
						if ((allowed >> (group + k)) & 1)
						{
							const int c = static_cast<int>(costs[k]) + (group + k == expected ? 1 : 4) * lambda;
							if (c < least)
							{
								least = c;
								best = group + k;
							}
						}
				}
				b->modes[j * 4 + i] = static_cast<uint8_t>(best);
				cost += least;
				if (cost > most)
					return INT32_MAX;
				Strip d, base;
				for (int k = 0; k < 4; ++k)
				{
					base.r[k] = _mm256_cvtepu8_epi16(_mm_cvtsi32_si128(static_cast<int>(p[best][k])));
					d.r[k] = _mm256_and_si256(_mm256_sub_epi16(want[k], base.r[k]), _mm256_setr_epi64x(-1, 0, 0, 0));
				}
				Forward(d);
				if (Quantize(d, *luma, true))
				{
					b->luma |= static_cast<uint16_t>(1 << (j * 4 + i));
					for (int u = 0; u < 4; ++u)
						_mm_storel_epi64(reinterpret_cast<__m128i*>(strips[j].at[u] + i * 4), _mm256_castsi256_si128(d.r[u]));
					Dequantize(d, *luma);
					Inverse(d);
				}
				else
					d = {};
				for (int k = 0; k < 4; ++k)
				{
					const int row = _mm_cvtsi128_si32(Rebuilt(base.r[k], d.r[k]));
					std::memcpy(to + size_t(k) * kCodedWidth, &row, 4);
				}
			}
			SetLumaCbp();
			return cost;
		}

		// ----- colour

		static __m256i Colours(const PadPicture& picture, size_t at)
		{
			return _mm256_cvtepu8_epi16(_mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(picture.U() + at)),
														   _mm_loadl_epi64(reinterpret_cast<const __m128i*>(picture.V() + at))));
		}
		void CodeColour()
		{
			const size_t at = size_t(y * 8) * kChromaWidth + x * 8;
			__m256i want[8], p[8];
			for (int i = 0; i < 8; ++i)
				want[i] = Colours(source, at + size_t(i) * kChromaWidth);
			const bool intra = b->Intra();
			b->chromaMode = 0;
			if (!intra)
				MoveColour(at, p);
			else
				PredictColour(at, want, p);
			const __m256i noDc = _mm256_set1_epi64x(static_cast<long long>(0xffffffffffff0000ull));
			Strip d[2];
			int dc[2][4];
			int some[2];
			for (int k = 0; k < 2; ++k)
			{
				for (int i = 0; i < 4; ++i)
					d[k].r[i] = _mm256_sub_epi16(want[k * 4 + i], p[k * 4 + i]);
				Forward(d[k]);
				alignas(32) int16_t first[16];
				_mm256_store_si256(reinterpret_cast<__m256i*>(first), d[k].r[0]);
				for (int plane = 0; plane < 2; ++plane)
					for (int i = 0; i < 2; ++i)
						dc[plane][k * 2 + i] = first[(plane * 2 + i) * 4];
				d[k].r[0] = _mm256_and_si256(d[k].r[0], noDc);
				some[k] = Quantize(d[k], *chroma, intra);
				colour[k].Keep(d[k]);
			}
			b->chroma = static_cast<uint8_t>((some[0] & 3) | (some[1] & 3) << 2 | (some[0] >> 2) << 4 | (some[1] >> 2) << 6);
			b->dc &= 1;
			const auto turn = [](int c[4]) {
				const int s0 = c[0] + c[1], d0 = c[0] - c[1], s1 = c[2] + c[3], d1 = c[2] - c[3];
				c[0] = s0 + s1;
				c[1] = d0 + d1;
				c[2] = s0 - s1;
				c[3] = d0 - d1;
			};
			for (int plane = 0; plane < 2; ++plane)
			{
				turn(dc[plane]);
				bool any = false;
				for (int i = 0; i < 4; ++i)
				{
					dc[plane][i] = chroma->Dc(dc[plane][i], intra);
					chromaDc[plane][i] = static_cast<int16_t>(dc[plane][i]);
					any |= dc[plane][i] != 0;
				}
				if (any)
				{
					b->dc |= static_cast<uint8_t>(2 << plane);
					turn(dc[plane]);
				}
			}
			b->cbp |= b->chroma ? 0x20 : b->dc & 6 ? 0x10 : 0;
			const bool rest = (b->cbp & 0x30) != 0;
			for (int k = 0; k < 2; ++k)
			{
				if (rest)
				{
					Dequantize(d[k], *chroma);
					alignas(32) int16_t first[16];
					_mm256_store_si256(reinterpret_cast<__m256i*>(first), d[k].r[0]);
					for (int plane = 0; plane < 2; ++plane)
						for (int i = 0; i < 2; ++i)
							first[(plane * 2 + i) * 4] = static_cast<int16_t>(((dc[plane][k * 2 + i] * chroma->dcDequant) << chroma->per) >> 5); // 8.5.11.2
					d[k].r[0] = _mm256_load_si256(reinterpret_cast<const __m256i*>(first));
					Inverse(d[k]);
				}
				else
					d[k] = {};
				for (int i = 0; i < 4; ++i)
				{
					const __m128i row = Rebuilt(p[k * 4 + i], d[k].r[i]);
					const size_t to = at + size_t(k * 4 + i) * kChromaWidth;
					_mm_storel_epi64(reinterpret_cast<__m128i*>(shown.U() + to), row);
					_mm_storeh_pd(reinterpret_cast<double*>(shown.V() + to), _mm_castsi128_pd(row));
				}
			}
		}
		void MoveColour(size_t at, __m256i p[8]) const // 8.4.2.2.2
		{
			const int fx = b->mv.x & 7, fy = b->mv.y & 7;
			at = static_cast<size_t>(static_cast<ptrdiff_t>(at) + ptrdiff_t(b->mv.y >> 3) * kChromaWidth + (b->mv.x >> 3));
			const auto across = [&](int row) {
				const size_t from = at + size_t(row) * kChromaWidth;
				const __m256i here = Colours(reference, from);
				return fx ? _mm256_add_epi16(_mm256_mullo_epi16(here, _mm256_set1_epi16(static_cast<short>(8 - fx))), _mm256_mullo_epi16(Colours(reference, from + 1), _mm256_set1_epi16(static_cast<short>(fx))))
						  : _mm256_slli_epi16(here, 3);
			};
			__m256i line = across(0);
			for (int i = 0; i < 8; ++i)
			{
				const __m256i next = fy || i < 7 ? across(i + 1) : line; // none is under the last one of a picture
				const __m256i sum = _mm256_add_epi16(_mm256_mullo_epi16(line, _mm256_set1_epi16(static_cast<short>(8 - fy))), _mm256_mullo_epi16(next, _mm256_set1_epi16(static_cast<short>(fy))));
				p[i] = _mm256_srli_epi16(_mm256_add_epi16(sum, _mm256_set1_epi16(32)), 6);
				line = next;
			}
		}
		void PredictColour(size_t at, const __m256i want[8], __m256i p[8])
		{
			const bool l = Usable(left), t = Usable(above);
			const uint8_t* planes[2] = {shown.U() + at, shown.V() + at};
			alignas(32) int16_t rows[8][16];
			// DC: each 4x4 block its own (8.3.4.1 to 8.3.4.3)
			for (int plane = 0; plane < 2; ++plane)
			{
				const uint8_t* c = planes[plane];
				int sumT[2] = {}, sumL[2] = {};
				for (int i = 0; i < 8; ++i)
				{
					sumT[i / 4] += t ? c[i - kChromaWidth] : 0;
					sumL[i / 4] += l ? c[ptrdiff_t(i) * kChromaWidth - 1] : 0;
				}
				for (int j = 0; j < 2; ++j)
					for (int i = 0; i < 2; ++i)
					{
						int v = 128;
						if (i == j && l && t)
							v = (sumT[i] + sumL[j] + 4) >> 3;
						else if (t && (i > j || !l || (i == j)))
							v = (sumT[i] + 2) >> 2;
						else if (l)
							v = (sumL[j] + 2) >> 2;
						for (int row = 0; row < 4; ++row)
							for (int k = 0; k < 4; ++k)
								rows[j * 4 + row][plane * 8 + i * 4 + k] = static_cast<int16_t>(v);
					}
			}
			const auto cost = [&](const __m256i q[8]) {
				int sum = 0;
				for (int k = 0; k < 2; ++k)
				{
					Strip d;
					for (int i = 0; i < 4; ++i)
						d.r[i] = _mm256_sub_epi16(want[k * 4 + i], q[k * 4 + i]);
					sum += Sum(Difference4(d));
				}
				return sum;
			};
			for (int i = 0; i < 8; ++i)
				p[i] = _mm256_load_si256(reinterpret_cast<const __m256i*>(rows[i]));
			int least = cost(p);
			__m256i q[8];
			const auto look = [&](uint8_t mode) {
				const int c = cost(q) + 2 * lambda;
				if (c >= least)
					return;
				least = c;
				b->chromaMode = mode;
				std::copy_n(q, 8, p);
			};
			if (l)
			{
				for (int i = 0; i < 8; ++i)
					q[i] = _mm256_set_m128i(_mm_set1_epi16(planes[1][ptrdiff_t(i) * kChromaWidth - 1]), _mm_set1_epi16(planes[0][ptrdiff_t(i) * kChromaWidth - 1]));
				look(1);
			}
			if (t)
			{
				const __m256i row = Colours(shown, at - kChromaWidth);
				std::fill_n(q, 8, row);
				look(2);
			}
		}

		// ----- choosing

		int64_t Error(const PadPicture& of) const // brightness, squared
		{
			const size_t at = size_t(y * 16) * kCodedWidth + x * 16;
			__m256i sum = _mm256_setzero_si256();
			for (int row = 0; row < 16; ++row)
			{
				const __m256i d = _mm256_sub_epi16(Pixels(source.Y() + at + size_t(row) * kCodedWidth), Pixels(of.Y() + at + size_t(row) * kCodedWidth));
				sum = _mm256_add_epi32(sum, _mm256_madd_epi16(d, d));
			}
			alignas(32) uint32_t parts[8];
			_mm256_store_si256(reinterpret_cast<__m256i*>(parts), sum);
			int64_t total = 0;
			for (uint32_t v : parts)
				total += v;
			return total;
		}
		bool StoodStill() const
		{
			const size_t at = size_t(y * 16) * kCodedWidth + x * 16, c = size_t(y * 8) * kChromaWidth + x * 8;
			for (int row = 0; row < 16; ++row)
				if (std::memcmp(source.Y() + at + size_t(row) * kCodedWidth, before.Y() + at + size_t(row) * kCodedWidth, 16) != 0)
					return false;
			for (int row = 0; row < 8; ++row)
				if (std::memcmp(source.U() + c + size_t(row) * kChromaWidth, before.U() + c + size_t(row) * kChromaWidth, 8) != 0 ||
					std::memcmp(source.V() + c + size_t(row) * kChromaWidth, before.V() + c + size_t(row) * kChromaWidth, 8) != 0)
					return false;
			return true;
		}
		void SetQp(int value, const std::pair<Scale, Scale>& scales)
		{
			qp = value;
			luma = &scales.first;
			chroma = &scales.second;
			lambda = std::max(1, static_cast<int>(std::lround(std::exp2((value - 12) / 6.0))));
		}

		void ChooseIntra(int most)
		{
			uint8_t mode = 2;
			const int cost16 = CostIntra16(mode);
			// smooth ground needs no closer look
			if (cost16 > 16 * lambda)
			{
				b->kind = Kind::Intra4;
				b->dc = 0;
				if (CodeIntra4(std::min(cost16, most)) != INT32_MAX)
					return;
			}
			b->kind = Kind::Intra16;
			b->mode16 = mode;
			CodeIntra16();
		}

		void Choose(bool predictable, int& sharpen)
		{
			ChooseKind(predictable, sharpen);
			if (b->Intra())
				b->mv = b->coded = {};
			else
				b->coded = {static_cast<int16_t>(b->mv.x - expected.x), static_cast<int16_t>(b->mv.y - expected.y)};
		}
		void ChooseKind(bool predictable, int& sharpen)
		{
			SetQp(rowQp, rowScales);
			b->dc = 0;
			if (!predictable)
			{
				ChooseIntra(INT32_MAX);
				return;
			}
			bool exact = false;
			if (sharpen > 0 && StoodStill() && Error(reference) > 256 * 2)
			{
				--sharpen;
				SetQp(still, sharp);
				exact = true;
			}
			const int inter = FindMotion(exact) + 2 * lambda;
			if (inter > 40 * lambda)
			{
				uint8_t mode = 2;
				const int cost16 = CostIntra16(mode);
				if (cost16 + 4 * lambda < inter)
				{
					ChooseIntra(inter);
					return;
				}
				if (!hurried && inter > 100 * lambda && (Usable(left) || Usable(above)))
				{
					b->kind = Kind::Intra4;
					if (CodeIntra4(inter - 4 * lambda) != INT32_MAX)
						return;
				}
			}
			b->kind = Kind::Inter;
			CodeInter();
			if (b->luma)
				return;
			// A slow fade is below what a 4x4 block's levels can say at this QP: it would stay behind for good. The DCs of an
			// Intra16 macroblock are four times as fine.
			const int64_t error = Error(shown);
			if (error <= 256 * 2)
				return;
			CostIntra16(b->mode16);
			b->kind = Kind::Intra16;
			CodeIntra16();
			if (Error(shown) + 256 >= error)
			{
				b->kind = Kind::Inter;
				b->dc = 0;
				CodeInter();
			}
		}

		// ----- writing (7.3.5, 9.3)

		void Coefficients(int category, const int16_t* levels, int count, int context)
		{
			// table 9-40
			constexpr int kMap[5] = {0, 15, 29, 44, 47}, kSize[5] = {0, 10, 20, 30, 39};
			int last = count - 1;
			while (last >= 0 && levels[last] == 0)
				--last;
			writer.Bin(85 + category * 4 + context, last >= 0);
			if (last < 0)
				return;
			const int map = 105 + kMap[category], end = 166 + kMap[category], size = 227 + kSize[category];
			for (int i = 0; i < count - 1 && i <= last; ++i)
			{
				const int place = category == 3 ? std::min(i, 2) : i;
				writer.Bin(map + place, levels[i] != 0);
				if (levels[i] != 0)
					writer.Bin(end + place, i == last);
			}
			int ones = 0, more = 0;
			for (int i = last; i >= 0; --i)
			{
				if (levels[i] == 0)
					continue;
				const int left = std::abs(levels[i]) - 1;
				writer.Bin(size + (more ? 0 : std::min(4, 1 + ones)), left > 0);
				if (left > 0)
				{
					const int place = size + 5 + std::min(4 - (category == 3), more);
					for (int k = 1; k < std::min(left, 14); ++k)
						writer.Bin(place, 1);
					if (left < 14)
						writer.Bin(place, 0);
					else
					{
						uint32_t rest = static_cast<uint32_t>(left - 14);
						int k = 0;
						for (; rest >= (1u << k); ++k)
						{
							writer.Bypass(1, 1);
							rest -= 1u << k;
						}
						writer.Bypass(0, 1);
						writer.Bypass(rest, k);
					}
					++more;
				}
				else
					++ones;
				writer.Bypass(levels[i] < 0, 1);
			}
		}
		void Scan(const Levels& from, int block, int first, int category, int context)
		{
			int16_t levels[16];
			for (int i = first; i < 16; ++i)
				levels[i - first] = from.at[kScanU[i]][block * 4 + kScanV[i]];
			Coefficients(category, levels, 16 - first, context);
		}

		void IntraType(int first, bool predicted)
		{
			// table 9-36: Intra4 is a 0; Intra16 says its mode and what it has coefficients of
			writer.Bin(first, b->kind == Kind::Intra16);
			if (b->kind != Kind::Intra16)
				return;
			const int base = predicted ? 17 : 3 + 2;
			writer.Terminate(false);
			writer.Bin(base + 1, (b->cbp & 15) != 0);
			const int colours = b->cbp >> 4;
			writer.Bin(base + 2, colours != 0);
			if (colours)
				writer.Bin(base + (predicted ? 2 : 3), colours == 2);
			writer.Bin(base + (predicted ? 3 : 4), b->mode16 >> 1);
			writer.Bin(base + (predicted ? 3 : 5), b->mode16 & 1);
		}

		void Write(bool predicted)
		{
			const bool intra = b->Intra();
			if (predicted)
			{
				writer.Bin(11 + (left != nullptr) + (above != nullptr), 0); // not skipped, as none is
				writer.Bin(14, intra);
				if (intra)
					IntraType(17, true);
				else
				{
					writer.Bin(15, 0); // one 16x16 part
					writer.Bin(16, 0);
				}
			}
			else
				IntraType(3 + (left && left->kind == Kind::Intra16) + (above && above->kind == Kind::Intra16), false);
			if (b->kind == Kind::Intra4)
				for (int n = 0; n < 16; ++n)
				{
					const int i = kOrderX[n], j = kOrderY[n], mode = b->modes[j * 4 + i], expected = ExpectedMode(i, j);
					writer.Bin(68, mode == expected);
					if (mode == expected)
						continue;
					const int rest = mode - (mode > expected);
					for (int k = 0; k < 3; ++k)
						writer.Bin(69, (rest >> k) & 1);
				}
			if (intra)
			{
				const auto other = [](const Block* n) { return n && n->Intra() && n->chromaMode != 0; };
				writer.Bin(64 + other(left) + other(above), b->chromaMode != 0);
				if (b->chromaMode)
				{
					writer.Bin(67, b->chromaMode != 1);
					if (b->chromaMode != 1)
						writer.Bin(67, 0); // 2; planar is never chosen
				}
			}
			else
			{
				WriteMotion(40, &Motion::x);
				WriteMotion(47, &Motion::y);
			}
			if (b->kind != Kind::Intra16)
				WriteCbp();
			const bool rest = b->cbp || b->kind == Kind::Intra16;
			if (rest)
				WriteQp();
			else
				lastChanged = false;
			b->qp = static_cast<uint8_t>(lastQp);
			if (rest)
				WriteRest(intra);
		}
		void WriteMotion(int context, int16_t Motion::*part) // 9.3.2.3, 9.3.3.1.1.7
		{
			const auto of = [&](const Block* n) { return n ? std::abs(n->coded.*part) : 0; };
			const int around = of(left) + of(above), value = b->coded.*part, size = std::abs(value);
			writer.Bin(context + (around > 32 ? 2 : around > 2 ? 1 : 0), size > 0);
			if (!size)
				return;
			for (int k = 1; k < 9; ++k)
			{
				writer.Bin(context + std::min(2 + k, 6), size > k);
				if (size == k)
					break;
			}
			if (size >= 9)
			{
				uint32_t rest = static_cast<uint32_t>(size - 9);
				int k = 3;
				for (; rest >= (1u << k); ++k)
				{
					writer.Bypass(1, 1);
					rest -= 1u << k;
				}
				writer.Bypass(0, 1);
				writer.Bypass(rest, k);
			}
			writer.Bypass(value < 0, 1);
		}
		void WriteCbp()
		{
			const auto empty = [](const Block* n, int bit) { return n && !((n->cbp >> bit) & 1); };
			const uint8_t c = b->cbp;
			writer.Bin(73 + empty(left, 1) + 2 * empty(above, 2), c & 1);
			writer.Bin(73 + !(c & 1) + 2 * empty(above, 3), (c >> 1) & 1);
			writer.Bin(73 + empty(left, 3) + 2 * !(c & 1), (c >> 2) & 1);
			writer.Bin(73 + !(c & 4) + 2 * !(c & 2), (c >> 3) & 1);
			const auto colours = [](const Block* n) { return n ? n->cbp >> 4 : 0; };
			writer.Bin(77 + (colours(left) != 0) + 2 * (colours(above) != 0), (c >> 4) != 0);
			if (c >> 4)
				writer.Bin(81 + (colours(left) == 2) + 2 * (colours(above) == 2), (c >> 4) == 2);
		}
		void WriteQp()
		{
			const int change = qp - lastQp;
			int steps = change > 0 ? 2 * change - 1 : -2 * change;
			writer.Bin(60 + lastChanged, steps != 0);
			lastChanged = steps != 0;
			lastQp = qp;
			if (!steps)
				return;
			writer.Bin(62, steps > 1);
			for (; steps > 1; --steps)
				writer.Bin(63, steps > 2);
		}
		void WriteRest(bool intra)
		{
			const auto of = [&](const Block* n, auto what) { return n ? static_cast<int>(what(*n)) : static_cast<int>(intra); };
			const auto lumaContext = [&](int i, int j) {
				const int a = i > 0 ? (b->luma >> (j * 4 + i - 1)) & 1 : of(left, [&](const Block& n) { return (n.luma >> (j * 4 + 3)) & 1; });
				const int t = j > 0 ? (b->luma >> (j * 4 - 4 + i)) & 1 : of(above, [&](const Block& n) { return (n.luma >> (12 + i)) & 1; });
				return a + 2 * t;
			};
			const auto dcContext = [&](int bit) {
				const auto has = [&](const Block& n) { return (n.dc >> bit) & 1; };
				return of(left, has) + 2 * of(above, has);
			};
			const bool sixteen = b->kind == Kind::Intra16;
			if (sixteen)
				Coefficients(0, dcLevels, 16, dcContext(0));
			for (int n = 0; n < 16; ++n)
				if ((b->cbp >> (n / 4)) & 1)
				{
					const int i = kOrderX[n], j = kOrderY[n];
					if ((b->luma >> (j * 4 + i)) & 1)
						Scan(strips[j], i, sixteen, sixteen ? 1 : 2, lumaContext(i, j));
					else
						writer.Bin(85 + (sixteen ? 4 : 8) + lumaContext(i, j), 0);
				}
			if (b->cbp >> 4)
				for (int plane = 0; plane < 2; ++plane)
					Coefficients(3, chromaDc[plane], 4, dcContext(1 + plane));
			if (b->cbp >> 4 != 2)
				return;
			for (int plane = 0; plane < 2; ++plane)
				for (int n = 0; n < 4; ++n)
				{
					const int i = n & 1, j = n >> 1, base = plane * 4;
					const int a = i ? (b->chroma >> (base + j * 2)) & 1 : of(left, [&](const Block& o) { return (o.chroma >> (base + j * 2 + 1)) & 1; });
					const int t = j ? (b->chroma >> (base + i)) & 1 : of(above, [&](const Block& o) { return (o.chroma >> (base + 2 + i)) & 1; });
					Scan(colour[j], plane * 2 + i, 1, 4, a + 2 * t);
				}
		}

		// ----- the deblocking filter (8.7), after the whole picture

		void SmoothColumn(int px, int py, const uint8_t strength[16], int index, bool isLuma)
		{
			uint8_t* rows[16];
			for (int i = 0; i < 16; ++i)
				rows[i] = isLuma ? shown.Y() + size_t(py + i) * kCodedWidth + px - 4
								 : (i < 8 ? shown.U() : shown.V()) + size_t(py + (i & 7)) * kChromaWidth + px - 4;
			__m128i columns[8];
			TurnIn(rows, columns);
			Edge e;
			for (int i = 0; i < 4; ++i)
			{
				e.p[i] = _mm256_cvtepu8_epi16(columns[3 - i]);
				e.q[i] = _mm256_cvtepu8_epi16(columns[4 + i]);
			}
			if (!Smooth(e, strength, index, isLuma))
				return;
			for (int i = 0; i < 4; ++i)
			{
				columns[3 - i] = Bytes(e.p[i]);
				columns[4 + i] = Bytes(e.q[i]);
			}
			TurnOut(columns, rows);
		}
		void SmoothRow(int px, int py, const uint8_t strength[16], int index, bool isLuma)
		{
			Edge e;
			const int reach = isLuma ? 4 : 2;
			const size_t stride = isLuma ? kCodedWidth : kChromaWidth;
			const auto load = [&](int row) { return isLuma ? Pixels(shown.Y() + size_t(py + row) * stride + px) : Colours(shown, size_t(py + row) * stride + px); };
			for (int i = 0; i < reach; ++i)
			{
				e.p[i] = load(-1 - i);
				e.q[i] = load(i);
			}
			if (!isLuma)
				e.p[2] = e.p[3] = e.q[2] = e.q[3] = _mm256_setzero_si256();
			if (!Smooth(e, strength, index, isLuma))
				return;
			for (int i = 0; i < (isLuma ? 3 : 1); ++i)
				for (const bool below : {false, true})
				{
					const __m128i row = Bytes(below ? e.q[i] : e.p[i]);
					const size_t at = size_t(py + (below ? i : -1 - i)) * stride + px;
					if (isLuma)
						_mm_storeu_si128(reinterpret_cast<__m128i*>(shown.Y() + at), row);
					else
					{
						_mm_storel_epi64(reinterpret_cast<__m128i*>(shown.U() + at), row);
						_mm_storeh_pd(reinterpret_cast<double*>(shown.V() + at), _mm_castsi128_pd(row));
					}
				}
		}
		void SmoothAll()
		{
			for (int my = 0; my < kDown; ++my)
				for (int mx = 0; mx < kAcross; ++mx)
				{
					const Block& n = blocks[size_t(my * kAcross + mx)];
					for (int way = 0; way < 2; ++way)
					{
						const bool across = way == 0; // the upright edges first
						for (int k = 0; k < 4; ++k)
						{
							const Block* o = &n;
							if (k == 0)
							{
								if (across ? mx == 0 : my == 0)
									continue;
								o = across ? &n - 1 : &n - kAcross;
							}
							uint8_t four[4];
							if (n.Intra() || o->Intra())
								std::memset(four, k == 0 ? 4 : 3, 4);
							else
							{
								const uint8_t moves = std::abs(n.mv.x - o->mv.x) >= 4 || std::abs(n.mv.y - o->mv.y) >= 4;
								for (int i = 0; i < 4; ++i)
								{
									const int here = across ? i * 4 + k : k * 4 + i;
									const int there = across ? i * 4 + ((k + 3) & 3) : ((k + 3) & 3) * 4 + i;
									four[i] = ((n.luma >> here) | (o->luma >> there)) & 1 ? 2 : moves;
								}
								if (!(four[0] | four[1] | four[2] | four[3]))
									continue;
							}
							uint8_t strength[16];
							for (int i = 0; i < 16; ++i)
								strength[i] = four[i / 4];
							const int px = mx * 16 + (across ? k * 4 : 0), py = my * 16 + (across ? 0 : k * 4);
							const int index = (n.qp + o->qp + 1) >> 1;
							across ? SmoothColumn(px, py, strength, index, true) : SmoothRow(px, py, strength, index, true);
							if (k & 1)
								continue;
							for (int i = 0; i < 16; ++i)
								strength[i] = four[(i & 7) / 2];
							const int colourIndex = (ChromaQp(n.qp) + ChromaQp(o->qp) + 1) >> 1;
							across ? SmoothColumn(px / 2, py / 2, strength, colourIndex, false) : SmoothRow(px / 2, py / 2, strength, colourIndex, false);
						}
					}
				}
		}

		void Encode(bool idr, EncodedPicture& out)
		{
			std::swap(shown, reference);
			out.idr = idr;
			out.blocks = {};
			between.Forget();
			if (idr)
				moved = {};
			writer.Start(out.bytes, !idr, kSliceQp);
			lastQp = kSliceQp;
			lastChanged = false;
			int sharpen = options.stillQp && !idr ? options.stillMost : 0;
			const int most = sharpen;
			std::array<size_t, kChunks> needed{};
			size_t rowFrom = 0;
			out.leastQp = kMostQp;
			out.mostQp = 0;
			const auto began = std::chrono::steady_clock::now();
			hurried = false;
			for (int n = 0; n < kBlocks; ++n)
			{
				x = n % kAcross;
				y = n / kAcross;
				if (x == 0)
				{
					rowFrom = out.bytes.size();
					ChooseRowQp(idr, rowFrom);
					if (mostUs)
						hurried = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count() * kDown > mostUs * (y + 1);
					out.leastQp = std::min(out.leastQp, rowQp);
					out.mostQp = std::max(out.mostQp, rowQp);
				}
				b = &blocks[size_t(n)];
				left = x ? b - 1 : nullptr;
				above = y ? b - kAcross : nullptr;
				Choose(!idr, sharpen);
				CodeColour();
				Write(!idr);
				writer.Terminate(n == kBlocks - 1);
				if (x == kAcross - 1)
					current[size_t(y)] = static_cast<double>(out.bytes.size() - rowFrom) * std::exp2(rowQp / 6.0);
				if (x == kAcross - 1 && (y + 1) % kRowsInChunk == 0)
					needed[size_t(y / kRowsInChunk)] = writer.Needed();
				(b->kind == Kind::Inter ? out.blocks.inter : b->kind == Kind::Intra4 ? out.blocks.intra4 : out.blocks.intra16)++;
			}
			out.blocks.sharpened = static_cast<uint32_t>(most - sharpen);
			// A chunk holds all that decoding its rows reads, and a byte more. None may be empty.
			while (out.bytes.size() < kChunks)
				out.bytes.push_back(0); // no real picture is this short
			size_t from = 0;
			for (size_t i = 0; i < kChunks; ++i)
			{
				const size_t end = i + 1 == kChunks ? out.bytes.size() : std::clamp(needed[i] + 1, from + 1, out.bytes.size() - (kChunks - 1 - i));
				out.ends[i] = static_cast<uint32_t>(end);
				from = end;
			}
			weight[idr] = current;
			if (!idr)
				finestQp = out.leastQp;
			SmoothAll();
			std::swap(source, before);
		}
	};

	PadEncoder::PadEncoder(const Options& options)
	{
		Options held = options;
		held.qp = std::clamp(held.qp, 12, 40);
		if (held.stillQp)
			held.stillQp = std::clamp(held.stillQp, 12, held.qp);
		m = std::make_unique<State>(held);
	}
	PadEncoder::~PadEncoder() = default;
	void PadEncoder::SetQp(int value)
	{
		value = std::clamp(value, 12, 40);
		if (value == m->options.qp)
			return;
		m->options.qp = value;
	}
	void PadEncoder::SetMost(size_t predicted, size_t idr) { m->mostBytes = {predicted, idr}; }
	void PadEncoder::SetFine(int qp, size_t bytes)
	{
		m->fineQp = qp ? std::clamp(qp, 12, 40) : 0;
		m->fineBytes = bytes;
	}
	void PadEncoder::SetTime(int64_t us) { m->mostUs = us; }
	PadPicture& PadEncoder::Source() { return m->source; }
	void PadEncoder::Encode(bool idr, EncodedPicture& encoded) { m->Encode(idr, encoded); }
	const PadPicture& PadEncoder::Shown() const { return m->shown; }
}
