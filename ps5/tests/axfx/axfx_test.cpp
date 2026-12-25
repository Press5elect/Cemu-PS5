// Cemu-PS5 - the sound effects of snd_user (src/Cafe/OS/libs/snd_user/AXFXEffects.h): one click into each, and when and how loud it
// comes back. The expected numbers were measured with the console's library at 48 kHz.
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
#include "../../../src/Cafe/OS/libs/snd_user/AXFXEffects.h"
#include <algorithm>
#include <cstdio>
#include <vector>

static int s_checks, s_failed;

static void Check(const char* what, long got, long wanted, long tolerance = 0)
{
	s_checks++;
	if (std::labs(got - wanted) <= tolerance)
		return;
	s_failed++;
	std::printf("axfx: %s: %ld, wanted %ld: FAILED\n", what, got, wanted);
}

// a click of 1000000 on the left in the fourth block; what comes out on each channel, counted from the click
struct Answer
{
	std::vector<int32_t> channel[3];

	template<typename T>
	explicit Answer(T run, int blocks = 40)
	{
		int32_t data[3][144];
		for (int b = 0; b < blocks; b++)
		{
			std::memset(data, 0, sizeof(data));
			if (b == 3)
				data[0][0] = 1000000;
			run(axfx::Block{{data[0], data[1], data[2]}, 144});
			for (int c = 0; b >= 3 && c < 3; c++)
				channel[c].insert(channel[c].end(), data[c], data[c] + 144);
		}
	}
};

int main()
{
	using Hi = axfx::Reverb<true>;
	using Std = axfx::Reverb<false>;
	std::vector<float> lines(200000);
	const auto reverb = [&](auto effect, const axfx::ReverbParams& p) {
		Check("the settings are valid", effect.AreValid(p), 1);
		effect.Init(p, 48000);
		return Answer([&](const axfx::Block& block) { effect.Process(lines.data(), block, nullptr, nullptr); });
	};
	Check("ReverbHi memory", Hi::MemSize(0.0f, 48000), 138892);
	Check("ReverbHi memory, 0.1 s before", Hi::MemSize(0.1f, 48000), 196492);
	Check("ReverbStd memory", Std::MemSize(0.0f, 48000), 74556);
	Check("ReverbStd memory, 0.1 s before", Std::MemSize(0.1f, 48000), 132156);

	// mode, longest and used pre-delay, mode, time, coloration, damping, crosstalk, early, late, out, send
	const Answer early = reverb(Hi{}, {0, 0, 0, 0, 2.0f, 0.5f, 0.5f, 0.5f, 1.0f, 0.0f, 1.0f, 0.0f});
	Check("ReverbHi early 1", early.channel[0][157], 240000, 1);
	Check("ReverbHi early 2", early.channel[0][479], -600000, 1);
	Check("ReverbHi early 3", early.channel[0][829], 180000, 1);
	Check("ReverbHi crosstalk", early.channel[1][157], 60000, 1);
	const Answer late = reverb(Hi{}, {0, 0.1f, 0.05f, 0, 2.0f, 0.5f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f});
	Check("ReverbHi is silent before its first echo", late.channel[0][4188], 0);
	Check("ReverbHi first echo", late.channel[0][4189], -37500, 1);
	Check("ReverbHi low-pass", late.channel[0][4190], -18750, 1);
	Check("ReverbHi second echo", late.channel[0][4236], 56250, 1);
	const Answer standardEarly = reverb(Std{}, {0, 0, 0, 0, 2.0f, 0.5f, 0.5f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f});
	Check("ReverbStd early 1", standardEarly.channel[0][163], 600000, 1);
	Check("ReverbStd early 2", standardEarly.channel[0][326], -198000, 1);
	const Answer standard = reverb(Std{}, {0, 0.1f, 0.05f, 0, 2.0f, 0.5f, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f});
	Check("ReverbStd first echo", standard.channel[0][4189], 75000, 1);
	Check("ReverbStd second echo", standard.channel[0][4338], -112500, 1);
	Check("ReverbHi refuses a gain over 1", Hi::AreValid({0, 0, 0, 0, 2.0f, 0.5f, 0.5f, 0.0f, 2.0f, 1.0f, 1.0f, 0.0f}), 0);
	Check("ReverbHi refuses a late mode it lacks", Hi::AreValid({0, 0, 0, 6, 2.0f, 0.5f, 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f}), 0);
	Check("ReverbHi refuses a pre-delay over the longest", Hi::AreValid({0, 0, 0.5f, 0, 2.0f, 0.5f, 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f}), 0);

	// a tail must end at zero, not in denormal numbers, which are many times slower
	std::fill(lines.begin(), lines.end(), 0.0f);
	const Answer tail = reverb(Hi{}, {0, 0, 0, 0, 0.3f, 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 1.0f, 0.0f});
	Check("the tail is heard", tail.channel[0][3000] != 0 || tail.channel[0][3001] != 0, 1);
	Hi hall;
	hall.Init({0, 0, 0, 0, 2.0f, 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 1.0f, 0.0f}, 48000);
	Answer([&](const axfx::Block& block) { hall.Process(lines.data(), block, nullptr, nullptr); }, 13000);
	Check("values left in the lines after 39 seconds", std::count_if(lines.begin(), lines.end(), [](float v) { return v != 0.0f; }), 0);

	axfx::Delay delay;
	delay.Init({960, 1440, 1920}, {64, 64, 64}, {128, 128, 128}, 32, 0);
	const Answer echo([&](const axfx::Block& block) { delay.Process((int32_t*)lines.data(), 0, block, nullptr, nullptr); });
	Check("Delay echo", echo.channel[0][960], 750000);
	Check("Delay low-pass", echo.channel[0][961], 187500);
	Check("Delay second echo", echo.channel[0][1920], 375000);
	Check("Delay other channel", echo.channel[1][1440], 0);
	std::printf("axfx: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed != 0;
}
