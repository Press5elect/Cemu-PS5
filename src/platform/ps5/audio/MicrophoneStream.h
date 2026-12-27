// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the microphone's sound from the console's rate (16 kHz, 256 samples every 16 ms) to the GamePad's (32 kHz,
// 96 samples every 3 ms), without the console: audio/PS5MicrophoneAPI.cpp (src/audio) owns one, ps5/tests/audio_test.cpp
// drives it.
//
//   - It starts with two of the console's blocks, so that one that comes late is not a hole; after a hole it waits for
//     two again.
//   - More than four blocks waiting (the game stood still) are cut to the newest two: a voice is heard now or not at all.
//   - Every second sample out is one that came in; the ones between are a sixteen-point windowed sinc's.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace ps5::audio
{
	class MicrophoneStream
	{
	public:
		static constexpr size_t kBlock = 256;

		void Push(const int16_t* samples, size_t count)
		{
			std::lock_guard lock(m_mutex);
			for (size_t i = 0; i < count; ++i)
			{
				if (m_count == kCapacity)
					Skip(1);
				m_ring[(m_read + m_count++) % kCapacity] = samples[i];
			}
			if (m_count > 4 * kBlock)
				Skip(m_count - 2 * kBlock);
		}

		// Fills `out` with `count` samples of twice the rate: silence while there is nothing.
		void Pull(int16_t* out, size_t count)
		{
			std::lock_guard lock(m_mutex);
			for (size_t i = 0; i < count; ++i)
			{
				if (m_between)
				{
					m_between = false;
					out[i] = Between();
					continue;
				}
				if (!m_started)
					m_started = m_count >= 2 * kBlock;
				if (m_started && m_count == 0)
				{
					m_started = false;
					++m_holes;
				}
				int16_t next = 0;
				if (m_started)
				{
					next = m_ring[m_read];
					Skip(1);
				}
				for (size_t k = kTaps - 1; k > 0; --k)
					m_last[k] = m_last[k - 1];
				m_last[0] = next;
				out[i] = m_last[kTaps / 2];
				m_between = true;
			}
		}

		void Clear()
		{
			std::lock_guard lock(m_mutex);
			m_read = m_count = 0;
			m_started = m_between = false;
			m_last = {};
		}

		uint64_t Holes() const
		{
			std::lock_guard lock(m_mutex);
			return m_holes;
		}

	private:
		static constexpr size_t kCapacity = 8 * kBlock, kTaps = 16;

		void Skip(size_t count)
		{
			m_read = (m_read + count) % kCapacity;
			m_count -= count;
		}

		// Half way between m_last[kTaps / 2] and the one after it, m_last[kTaps / 2 - 1]
		int16_t Between() const
		{
			static const std::array<float, kTaps / 2> weights = [] {
				std::array<float, kTaps / 2> w{};
				float sum = 0.f;
				for (size_t k = 0; k < w.size(); ++k)
				{
					const double x = k + 0.5, a = M_PI * x / (kTaps / 2);
					w[k] = static_cast<float>(std::sin(M_PI * x) / (M_PI * x) * (0.42 + 0.5 * std::cos(a) + 0.08 * std::cos(2 * a)));
					sum += 2.f * w[k];
				}
				for (float& v : w)
					v /= sum;
				return w;
			}();
			float v = 0.f;
			for (size_t k = 0; k < weights.size(); ++k)
				v += weights[k] * (float(m_last[kTaps / 2 + k]) + float(m_last[kTaps / 2 - 1 - k]));
			return static_cast<int16_t>(std::lround(std::fmin(std::fmax(v, -32768.f), 32767.f)));
		}

		mutable std::mutex m_mutex;
		std::array<int16_t, kCapacity> m_ring{};
		std::array<int16_t, kTaps> m_last{}; // the newest first
		size_t m_read = 0, m_count = 0;
		bool m_started = false, m_between = false;
		uint64_t m_holes = 0;
	};
} // namespace ps5::audio
