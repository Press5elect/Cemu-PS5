// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one audio stream from Cemu's blocks to the console's AudioOut grains, without the
// console: the ring, the mix to the port's channels, the volume, the pause and the counts the boot log
// gives. audio/PS5AudioAPI.cpp (src/audio) owns one per open port and its output thread; the host
// test (ps5/tests/audio_test.cpp) drives it with a clock of its own.
//
// Cemu hands over blocks (AXOut: 576 frames, 12 ms at 48 kHz) at the guest's pace and asks whether
// it needs more (NeedAdditionalBlocks: fewer than its latency setting, "delay", in blocks). AudioOut
// takes a grain (256 frames) whenever the port is ready, at the console's audio clock.
//   - The stream starts once `delay` blocks are queued (primed), so the first grains are never short;
//     after an underrun (a grain the queue could not fill) it waits for `delay` blocks again.
//   - A queue whose low point over a quarter of a second is more than a grain past the delay (the
//     audio clock a little slower than the guest's) is trimmed by one frame a grain until it is back,
//     so the latency stays where Cemu's setting puts it (A/V sync).
//   - A full ring (Cemu's kBlockCount) drops the block, as Cemu's own backends do.
//   - Paused: silence out, nothing taken from the queue, nothing counted; the resume carries on from
//     the same sample.
// Surround (6 channels, FL FR FC LFE BL BR as Cemu sends them) is mixed down to two (centre and
// surrounds at -3 dB, LFE left out); a one-channel port gets the two sides' mean.
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace ps5::audio
{
	struct StreamStats
	{
		uint64_t blocks = 0;		 // blocks queued
		uint64_t dropped = 0;		 // blocks dropped on a full ring
		uint64_t grains = 0;		 // grains given out while playing (not paused)
		uint64_t underruns = 0;		 // of those, grains the queue could not fill once started
		uint64_t silentFrames = 0;	 // frames of silence in those short grains
		uint64_t trimmedFrames = 0;	 // frames left out to keep the latency
		uint64_t pausedGrains = 0;	 // grains of silence while paused
		size_t maxQueuedFrames = 0;
	};

	class AudioStream
	{
	public:
		// inChannels: Cemu's (1, 2 or 6); outChannels: the port's (1 or 2); capacityBlocks: Cemu's kBlockCount
		AudioStream(uint32_t inChannels, uint32_t framesPerBlock, uint32_t capacityBlocks, uint32_t outChannels);

		void SetDelayBlocks(uint32_t blocks); // Cemu's latency (audio_delay), at least 1
		void SetVolume(int percent);		  // Cemu's 0 to 100
		void SetPlaying(bool playing);		  // Cemu's Play/Stop
		void SetPaused(bool paused);		  // the quick menu's pause
		bool Paused() const;

		bool Push(const int16_t* block); // one of Cemu's blocks; false: the ring was full (dropped)
		uint32_t DelayBlocks() const;	 // what it holds to
		bool NeedMore() const;			 // fewer than the delay's blocks queued
		size_t QueuedFrames() const;

		// Fills `frames` frames of the port's channels (silence where there is nothing to play).
		void Pull(int16_t* out, uint32_t frames);

		StreamStats Stats() const;
		uint32_t InChannels() const { return m_in; }
		uint32_t OutChannels() const { return m_out; }

	private:
		size_t QueuedLocked() const { return m_count; }
		void MixFrame(const int16_t* in, int16_t* out) const;

		const uint32_t m_in, m_framesPerBlock, m_capacityBlocks, m_out;
		mutable std::mutex m_mutex;
		std::vector<int16_t> m_ring; // capacity frames x m_in
		size_t m_capacity = 0;		 // frames
		size_t m_read = 0, m_count = 0;
		uint32_t m_delayBlocks = 2;
		float m_volume = 1.f;
		bool m_playing = false, m_paused = false, m_primed = false;
		static constexpr uint32_t kTrimWindow = 48; // grains (about a quarter of a second)
		size_t m_windowMin = SIZE_MAX;
		uint32_t m_windowGrains = 0;
		size_t m_trimBudget = 0;
		StreamStats m_stats;
	};
}
