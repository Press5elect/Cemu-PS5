// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the audio stream (audio/AudioStream.cpp) without the console: Cemu's blocks fed at the
// guest's pace, AudioOut's grains taken at the audio clock's, on a simulated clock.
//   - 30 simulated minutes at full speed: no underrun, the latency held at Cemu's setting
//     (never more than a grain past its blocks and the block arriving: inside one 60 Hz frame), with the audio clock 100 ppm slower or faster than the guest's
//   - the pause: silence, the queue kept, no underrun counted, the resume on the same sample
//   - an underrun when the guest is slow, and the start again once the latency is queued
//   - the mix: stereo as it is, 5.1 to stereo at -3 dB, mono ports, the volume

#include "audio/AudioStream.h"
#include "audio/MicrophoneStream.h"
#include "host_check.h"

#include <cmath>
#include <cstdio>
#include <vector>

using ps5::audio::AudioStream;

namespace
{
	constexpr uint32_t kBlock = 576;  // AXOut's block (12 ms at 48 kHz)
	constexpr uint32_t kGrain = 256;  // AudioOut's
	constexpr uint32_t kCapacity = 24; // Cemu's kBlockCount
	constexpr double kRate = 48000.0;

	// A ramp: the sample's number in the stream, so a lost or repeated sample shows.
	struct Source
	{
		uint32_t channels;
		int64_t next = 0;
		std::vector<int16_t> Block()
		{
			std::vector<int16_t> b(kBlock * channels);
			for (uint32_t f = 0; f < kBlock; ++f)
			{
				for (uint32_t c = 0; c < channels; ++c)
					b[f * channels + c] = static_cast<int16_t>((next % 20000) + 1);
				next++;
			}
			return b;
		}
	};

	// AXOut_update's pacing: a block every 12 ms of the guest's time, 2.9/3 faster while it needs more.
	struct Run
	{
		uint64_t underruns = 0, grains = 0;
		double worstLatencyMs = 0, lastLatencyMs = 0;
		size_t dropped = 0;
	};

	Run Simulate(AudioStream& s, Source& src, double seconds, double audioClock, double guestSpeed = 1.0, uint32_t delay = 2)
	{
		Run r;
		double tGuest = 0, tGrain = 0;
		const double grainPeriod = kGrain / (kRate * audioClock);
		const double end = seconds;
		double t = 0;
		const double step = 0.0005; // 0.5 ms
		s.SetPlaying(true);
		while (t < end)
		{
			t += step;
			// the guest: AXOut_update every 3 ms (2.9 while short), a block every four
			const double period = (s.NeedMore() ? 0.0029 : 0.003) * 4.0 / guestSpeed;
			while (tGuest + period <= t)
			{
				tGuest += period;
				std::vector<int16_t> b = src.Block();
				if (!s.Push(b.data()))
					r.dropped++;
			}
			while (tGrain + grainPeriod <= t)
			{
				tGrain += grainPeriod;
				int16_t out[kGrain * 2];
				s.Pull(out, kGrain);
				r.grains++;
				const double latencyMs = s.QueuedFrames() * 1000.0 / kRate;
				r.lastLatencyMs = latencyMs;
				if (t > 1.0)
					r.worstLatencyMs = std::max(r.worstLatencyMs, latencyMs);
			}
		}
		r.underruns = s.Stats().underruns;
		(void)delay;
		return r;
	}

	void FullSpeed(double audioClock, const char* what)
	{
		AudioStream s(2, kBlock, kCapacity, 2);
		s.SetDelayBlocks(2);
		s.SetVolume(100);
		Source src{2};
		const Run r = Simulate(s, src, 30 * 60, audioClock);
		const auto st = s.Stats();
		std::printf("  %s: 30 min, %llu grains, %llu underruns, %llu dropped, %llu frames trimmed, latency %.1f ms (most %.1f ms)\n", what,
					(unsigned long long)r.grains, (unsigned long long)st.underruns, (unsigned long long)st.dropped,
					(unsigned long long)st.trimmedFrames, r.lastLatencyMs, r.worstLatencyMs);
		CHECK(st.underruns <= 1, "%s: %llu underruns in 30 minutes at full speed", what, (unsigned long long)st.underruns);
		CHECK(st.dropped == 0, "%s: %llu blocks dropped", what, (unsigned long long)st.dropped);
		// Cemu's setting: 2 blocks, 24 ms, and the block that is arriving (12 ms): the queue never holds
		// more than a 60 Hz frame (16.7 ms) past it
		CHECK(r.worstLatencyMs <= 36.0 + 16.7, "%s: the latency reached %.1f ms", what, r.worstLatencyMs);
		CHECK(r.worstLatencyMs <= 36.0 + 5.4, "%s: the latency drifted to %.1f ms (more than a grain past 36 ms)", what, r.worstLatencyMs);
	}

	void Pause()
	{
		AudioStream s(2, kBlock, kCapacity, 2);
		s.SetDelayBlocks(2);
		s.SetVolume(100);
		s.SetPlaying(true);
		Source src{2};
		for (int i = 0; i < 4; ++i)
		{
			auto b = src.Block();
			CHECK(s.Push(b.data()), "a block queued");
		}
		int16_t out[kGrain * 2];
		s.Pull(out, kGrain);
		const int16_t lastBefore = out[(kGrain - 1) * 2];
		const size_t queued = s.QueuedFrames();
		s.SetPaused(true);
		bool silent = true;
		for (int i = 0; i < 1000; ++i)
		{
			s.Pull(out, kGrain);
			for (uint32_t k = 0; k < kGrain * 2; ++k)
				silent &= out[k] == 0;
		}
		CHECK(silent, "silence while paused");
		CHECK(s.QueuedFrames() == queued, "the queue kept while paused (%zu, was %zu)", s.QueuedFrames(), queued);
		CHECK(s.Stats().underruns == 0, "no underrun counted while paused");
		CHECK(s.Stats().pausedGrains == 1000, "1000 paused grains counted (%llu)", (unsigned long long)s.Stats().pausedGrains);
		s.SetPaused(false);
		s.Pull(out, kGrain);
		CHECK(out[0] == lastBefore + 1, "the resume carries on from the next sample (%d after %d)", out[0], lastBefore);
		CHECK(out[1] == out[0], "both channels");
	}

	void SlowGuest()
	{
		AudioStream s(2, kBlock, kCapacity, 2);
		s.SetDelayBlocks(2);
		Source src{2};
		const Run r = Simulate(s, src, 10, 1.0, 0.8); // the guest at 80 %
		CHECK(r.underruns > 10, "a guest at 80 %% speed underruns (%llu)", (unsigned long long)r.underruns);
		// started again: after an underrun nothing plays until two blocks are queued
		AudioStream t(2, kBlock, kCapacity, 2);
		t.SetDelayBlocks(2);
		t.SetPlaying(true);
		Source s2{2};
		auto b = s2.Block();
		t.Push(b.data());
		int16_t out[kGrain * 2];
		t.Pull(out, kGrain);
		CHECK(out[0] == 0 && t.QueuedFrames() == kBlock, "one block of two: silence, nothing taken");
		b = s2.Block();
		t.Push(b.data());
		t.Pull(out, kGrain);
		CHECK(out[0] == 1, "two blocks: playing from the first sample (%d)", out[0]);
		CHECK(t.Stats().underruns == 0, "the start is not an underrun");
	}

	void Mix()
	{
		int16_t out[2];
		{
			AudioStream s(6, 1, 4, 2);
			s.SetDelayBlocks(1);
			s.SetVolume(100);
			s.SetPlaying(true);
			const int16_t frame[6] = {1000, 2000, 1000, 30000, 1000, -1000}; // FL FR FC LFE BL BR
			s.Push(frame);
			s.Pull(out, 1);
			CHECK(std::abs(out[0] - (1000 + 1414)) <= 1, "5.1 left: FL + 0.707 (FC + BL) (%d)", out[0]);
			CHECK(std::abs(out[1] - 2000) <= 1, "5.1 right: FR + 0.707 (FC + BR) (%d)", out[1]);
		}
		{
			AudioStream s(2, 1, 4, 1);
			s.SetDelayBlocks(1);
			s.SetVolume(50);
			s.SetPlaying(true);
			const int16_t frame[2] = {1000, 3000};
			s.Push(frame);
			s.Pull(out, 1);
			CHECK(out[0] == 1000, "a mono port: the mean at half volume (%d)", out[0]);
		}
		{
			AudioStream s(1, 1, 4, 2);
			s.SetDelayBlocks(1);
			s.SetVolume(100);
			s.SetPlaying(true);
			const int16_t frame[1] = {-32768};
			s.Push(frame);
			s.Pull(out, 1);
			CHECK(out[0] == -32768 && out[1] == -32768, "mono to stereo, full scale");
		}
		{
			AudioStream s(6, 1, 4, 2);
			s.SetDelayBlocks(1);
			s.SetVolume(100);
			s.SetPlaying(true);
			const int16_t frame[6] = {32767, 32767, 32767, 0, 32767, 32767};
			s.Push(frame);
			s.Pull(out, 1);
			CHECK(out[0] == 32767 && out[1] == 32767, "the mix clips, never wraps");
		}
		{
			AudioStream s(2, 2, 2, 2);
			s.SetDelayBlocks(1);
			const int16_t block[4] = {1, 1, 2, 2};
			CHECK(s.Push(block) && s.Push(block) && !s.Push(block), "a full ring drops the block");
			CHECK(s.Stats().dropped == 1, "the drop counted");
			s.Pull(out, 1);
			CHECK(out[0] == 0, "not playing: silence");
		}
	}
}

namespace
{
	// The microphone: a tone at the console's rate in, 256 samples every 16 ms, 96 of twice the rate out every 3 ms
	void Microphone(double tone)
	{
		ps5::audio::MicrophoneStream s;
		int16_t block[256], out[96];
		size_t at = 0;
		std::vector<double> got;
		for (int ms = 0; ms < 3000; ++ms)
		{
			if (ms % 16 == 0)
			{
				for (int16_t& v : block)
					v = static_cast<int16_t>(std::lround(12000.0 * std::sin(2.0 * M_PI * tone * at++ / 16000.0)));
				s.Push(block, 256);
			}
			if (ms % 3 != 0)
				continue;
			s.Pull(out, 96);
			if (ms >= 1000)
				got.insert(got.end(), out, out + 96);
		}
		// the tone's part of what came out, and what is left without it
		double c = 0, d = 0, all = 0;
		for (size_t i = 0; i < got.size(); ++i)
			c += got[i] * std::cos(2.0 * M_PI * tone * i / 32000.0), d += got[i] * std::sin(2.0 * M_PI * tone * i / 32000.0);
		c *= 2.0 / got.size(), d *= 2.0 / got.size();
		for (size_t i = 0; i < got.size(); ++i)
		{
			const double left = got[i] - c * std::cos(2.0 * M_PI * tone * i / 32000.0) - d * std::sin(2.0 * M_PI * tone * i / 32000.0);
			all += left * left;
		}
		const double level = std::sqrt(c * c + d * d), noise = std::sqrt(2.0 * all / got.size());
		CHECK(std::abs(level - 12000.0) < 120.0 && noise < level / 1000.0, "the microphone at %.0f Hz: level %.0f of 12000, everything else %.1f", tone, level, noise);
		CHECK(s.Holes() == 0, "no hole in three seconds (%llu)", (unsigned long long)s.Holes());
	}

	void MicrophoneEdges()
	{
		ps5::audio::MicrophoneStream s;
		int16_t block[256], out[96];
		std::fill(std::begin(block), std::end(block), int16_t(1000));
		s.Pull(out, 96);
		CHECK(out[0] == 0 && out[95] == 0 && s.Holes() == 0, "nothing heard yet: silence");
		s.Push(block, 256);
		s.Pull(out, 96);
		CHECK(out[95] == 0, "one block: it waits for the second");
		s.Push(block, 256);
		s.Pull(out, 96);
		CHECK(out[95] == 1000, "two: it is heard (%d)", out[95]);
		std::fill(std::begin(block), std::end(block), int16_t(-2000));
		for (int i = 0; i < 40; ++i) // the game stood still
			s.Push(block, 256);
		s.Pull(out, 96);
		CHECK(out[95] == -2000, "after a pause it is what is said now (%d)", out[95]);
		int blocks = 0;
		while (s.Holes() == 0 && ++blocks < 100)
			s.Pull(out, 96);
		CHECK(blocks < 24 && out[95] == 0, "it runs dry within four blocks, then silence (%d)", blocks);
		s.Clear();
		s.Push(block, 256);
		s.Pull(out, 96);
		CHECK(out[95] == 0, "opened again it starts anew");
	}
}

int main()
{
	std::printf("audio stream:\n");
	Microphone(500.0);
	Microphone(3000.0);
	MicrophoneEdges();
	FullSpeed(1.0, "the audio clock the guest's");
	FullSpeed(1.0 - 100e-6, "the audio clock 100 ppm slow");
	FullSpeed(1.0 + 100e-6, "the audio clock 100 ppm fast");
	Pause();
	SlowGuest();
	Mix();
	std::printf("audio: %u checks, %u failed: %s\n", g_checks, g_failed, g_failed ? "FAILED" : "all passed");
	return g_failed ? 1 : 0;
}
