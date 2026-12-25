// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one audio stream from Cemu's blocks to AudioOut grains. See AudioStream.h.

#include "AudioStream.h"

#include "../diag/PerfStats.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace ps5::audio
{
	AudioStream::AudioStream(uint32_t inChannels, uint32_t framesPerBlock, uint32_t capacityBlocks, uint32_t outChannels)
		: m_in(std::max<uint32_t>(1, inChannels)), m_framesPerBlock(std::max<uint32_t>(1, framesPerBlock)),
		  m_capacityBlocks(std::max<uint32_t>(2, capacityBlocks)), m_out(outChannels == 1 ? 1 : 2)
	{
		m_capacity = static_cast<size_t>(m_framesPerBlock) * m_capacityBlocks;
		m_ring.assign(m_capacity * m_in, 0);
	}

	void AudioStream::SetDelayBlocks(uint32_t blocks)
	{
		std::lock_guard lock(m_mutex);
		m_delayBlocks = std::clamp<uint32_t>(blocks, 1, m_capacityBlocks - 1);
	}

	void AudioStream::SetVolume(int percent)
	{
		std::lock_guard lock(m_mutex);
		m_volume = std::clamp(percent, 0, 100) / 100.f;
	}

	void AudioStream::SetPlaying(bool playing)
	{
		std::lock_guard lock(m_mutex);
		m_playing = playing;
	}

	void AudioStream::SetPaused(bool paused)
	{
		std::lock_guard lock(m_mutex);
		m_paused = paused;
	}

	bool AudioStream::Paused() const
	{
		std::lock_guard lock(m_mutex);
		return m_paused;
	}

	bool AudioStream::Push(const int16_t* block)
	{
		std::lock_guard lock(m_mutex);
		if (m_count + m_framesPerBlock > m_capacity)
		{
			m_stats.dropped++;
			return false;
		}
		size_t write = (m_read + m_count) % m_capacity;
		for (uint32_t f = 0; f < m_framesPerBlock; ++f)
		{
			std::memcpy(&m_ring[write * m_in], block + static_cast<size_t>(f) * m_in, m_in * sizeof(int16_t));
			write = write + 1 == m_capacity ? 0 : write + 1;
		}
		m_count += m_framesPerBlock;
		m_stats.blocks++;
		m_stats.maxQueuedFrames = std::max(m_stats.maxQueuedFrames, m_count);
		return true;
	}

	uint32_t AudioStream::DelayBlocks() const
	{
		std::lock_guard lock(m_mutex);
		return m_delayBlocks;
	}

	bool AudioStream::NeedMore() const
	{
		std::lock_guard lock(m_mutex);
		return m_count < static_cast<size_t>(m_delayBlocks) * m_framesPerBlock;
	}

	size_t AudioStream::QueuedFrames() const
	{
		std::lock_guard lock(m_mutex);
		return m_count;
	}

	void AudioStream::MixFrame(const int16_t* in, int16_t* out) const
	{
		float left, right;
		if (m_in == 1)
			left = right = in[0];
		else if (m_in < 6)
		{
			left = in[0];
			right = in[1];
		}
		else
		{
			// FL FR FC LFE BL BR: the centre and the surrounds at -3 dB, the LFE left out
			constexpr float k = 0.70710678f;
			left = in[0] + k * (in[2] + in[4]);
			right = in[1] + k * (in[2] + in[5]);
		}
		auto clip = [](float v) { return static_cast<int16_t>(std::clamp(v, -32768.f, 32767.f)); };
		if (m_out == 1)
			out[0] = clip((left + right) * 0.5f * m_volume);
		else
		{
			out[0] = clip(left * m_volume);
			out[1] = clip(right * m_volume);
		}
	}

	void AudioStream::Pull(int16_t* out, uint32_t frames)
	{
		std::lock_guard lock(m_mutex);
		std::memset(out, 0, static_cast<size_t>(frames) * m_out * sizeof(int16_t));
		if (!m_playing)
			return;
		if (m_paused)
		{
			m_stats.pausedGrains++;
			return;
		}
		m_stats.grains++;
		const size_t delayFrames = static_cast<size_t>(m_delayBlocks) * m_framesPerBlock;
		if (!m_primed)
		{
			if (m_count < delayFrames)
				return; // starting: silence until the latency's blocks are there
			m_primed = true;
		}
		// The latency kept: the fewest frames queued over a window of grains is what the queue holds
		// beyond the arriving blocks; past the delay by more than a grain, a frame a grain is left out
		// until it is back (0.4 % of the grain, never a block at once).
		m_windowMin = std::min(m_windowMin, m_count);
		if (++m_windowGrains >= kTrimWindow)
		{
			m_trimBudget = m_windowMin > delayFrames + 2 * static_cast<size_t>(frames) ? m_windowMin - delayFrames - frames : 0;
			m_windowMin = SIZE_MAX;
			m_windowGrains = 0;
		}
		if (m_trimBudget > 0 && m_count > frames)
		{
			m_read = m_read + 1 == m_capacity ? 0 : m_read + 1;
			m_count--;
			m_trimBudget--;
			m_stats.trimmedFrames++;
		}
		const uint32_t take = static_cast<uint32_t>(std::min<size_t>(m_count, frames));
		for (uint32_t f = 0; f < take; ++f)
		{
			MixFrame(&m_ring[m_read * m_in], out + static_cast<size_t>(f) * m_out);
			m_read = m_read + 1 == m_capacity ? 0 : m_read + 1;
		}
		m_count -= take;
		if (take < frames)
		{
			m_stats.underruns++;
			ps5::perf::g_audioUnderruns.fetch_add(1, std::memory_order_relaxed);
			m_stats.silentFrames += frames - take;
			m_primed = false;
		}
	}

	StreamStats AudioStream::Stats() const
	{
		std::lock_guard lock(m_mutex);
		return m_stats;
	}
}
