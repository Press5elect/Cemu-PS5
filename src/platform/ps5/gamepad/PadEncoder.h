// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the H.264 encoder for the Wii U GamePad's screen. The GamePad's decoder has its parameter sets and slice
// headers built in and is told nothing: 864x480 of which 854 columns are shown, one slice, CABAC, QP 32 at its start,
// one reference picture, deblocking on, constrained intra prediction, no 8x8 transform. What is made here stays inside
// what is known to work on a real GamePad (Barista's, libdrc's and Cemu-GP's findings): no planar prediction, no skipped
// macroblocks, and one motion vector for each macroblock, no longer than a Wii U's own are (70 and 55 pixels) and never to
// a place outside the picture.
// One thread, no locks; written from ITU-T H.264, for processors with AVX2.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ps5::gamepad
{
	constexpr int kCodedWidth = 864, kCodedHeight = 480, kShownWidth = 854;
	constexpr int kChunks = 5; // of 6 macroblock rows each

	// 4:2:0, no gaps between rows.
	struct PadPicture
	{
		static constexpr size_t kLuma = size_t{kCodedWidth} * kCodedHeight, kChroma = kLuma / 4;
		std::vector<uint8_t> bytes = std::vector<uint8_t>(kLuma + 2 * kChroma + 32);
		uint8_t* Y() { return bytes.data(); }
		uint8_t* U() { return bytes.data() + kLuma; }
		uint8_t* V() { return bytes.data() + kLuma + kChroma; }
		const uint8_t* Y() const { return bytes.data(); }
		const uint8_t* U() const { return bytes.data() + kLuma; }
		const uint8_t* V() const { return bytes.data() + kLuma + kChroma; }
		void Black();
	};

	// RGBA of any size to the coded picture: BT.601, 16..235; another size than 854x480 is scaled. The ten columns that
	// are not shown repeat the last one.
	void ToPadPicture(const uint8_t* rgba, int width, int height, PadPicture& picture);

	struct EncodedPicture
	{
		bool idr = false;
		std::vector<uint8_t> bytes;			// the slice's data alone, without emulation prevention
		std::array<uint32_t, kChunks> ends{}; // where each chunk ends in it; none is empty
		struct { uint32_t inter = 0, intra4 = 0, intra16 = 0, sharpened = 0; } blocks;
		int leastQp = 0, mostQp = 0; // of its rows
	};

	class PadEncoder
	{
	public:
		struct Options
		{
			int qp = 32;	  // 12..40; other than 32, the first macroblock with coefficients says so
			int stillQp = 0;  // where the picture stands still and is not yet exact, at most stillMost macroblocks a picture; 0: off
			int stillMost = 120;
		};
		explicit PadEncoder(const Options& options);
		~PadEncoder();
		void SetQp(int qp); // from the next picture on
		// From the next picture on: how many bytes a predicted picture and an IDR may have, 0: any number. The QP rises from one
		// macroblock row to the next, to 40 at most, where the picture would get bigger. A picture of noise still can.
		void SetMost(size_t predicted, size_t idr);
		// Where a predicted picture stays under `bytes` with it, its QP goes below SetQp's, to `qp` at the least. 0: never.
		void SetFine(int qp, size_t bytes);
		// A picture whose rows take longer than their share of this is searched less thoroughly from there on, so that it is
		// ready for its slot. 0: never.
		void SetTime(int64_t us);
		// To be filled before each Encode.
		PadPicture& Source();
		void Encode(bool idr, EncodedPicture& encoded);
		// What the GamePad shows after the last picture, if it decodes as the standard says.
		const PadPicture& Shown() const;

	private:
		struct State;
		std::unique_ptr<State> m;
	};
}
