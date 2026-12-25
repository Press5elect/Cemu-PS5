#pragma once
// The chorus of snd_user and snduser2 (AXFXChorus*, AXFXChorusExp*, and the old 2, 4 and 6 channel ones).
//
// Own code after the usual design: a delay line for each channel, read at a place that a slow wave moves to and fro, with four samples
// interpolated. No Cemu headers here, so that ps5/tests/axfx builds on its own.
#include "AXFXEffects.h"

namespace axfx
{
	struct ChorusParams
	{
		float delay; // milliseconds
		float depth; // share of the delay
		float rate;	 // Hz
		float feedback;
		float outGain;
		float sendGain;
	};

	template<int N>
	class Chorus
	{
	  public:
		static bool AreValid(const ChorusParams& p)
		{
			return p.delay >= 0.1f && p.delay <= 50.0f && p.depth >= 0.0f && p.depth <= 1.0f && p.rate >= 0.1f && p.rate <= 2.0f && p.feedback >= 0.0f &&
				   p.feedback < 1.0f && p.outGain >= 0.0f && p.outGain <= 1.0f && p.sendGain >= 0.0f && p.sendGain <= 1.0f;
		}

		// length: samples for each channel
		static uint32_t MemSize(uint32_t length)
		{
			return N * length * sizeof(float);
		}

		// silence, and the place in the line that p.delay asks for. skip: the next block stays as it is
		// delayRate: the sample rate the delay before the wave is counted with
		void Reset(float* lines, uint32_t length, const ChorusParams& p, uint32_t delayRate, uint32_t sampleRate, uint32_t waveRate, bool skip)
		{
			m_length = length;
			std::memset(lines, 0, N * length * sizeof(float));
			std::memset(m_history, 0, sizeof(m_history));
			m_write = 0;
			m_head = m_fetch = (length - (uint32_t)(p.delay * ((float)delayRate / 1000.0f))) << 16;
			SetParams(p, sampleRate, waveRate, skip);
		}

		// The wave starts again, the sound in the lines stays. waveRate: the sample rate the wave is counted with
		void SetParams(const ChorusParams& p, uint32_t sampleRate, uint32_t waveRate, bool skip)
		{
			const float delay = p.delay * ((float)sampleRate / 1000.0f);
			float depth = delay * p.depth;
			if (depth >= delay)
				depth = std::max(depth - 1.0f, 0.0f);
			const float samplesPerStep = (float)waveRate / p.rate / 256.0f;
			m_waveStep = (uint32_t)(p.rate * 256.0f / (float)waveRate * 65536.0f);
			m_depth = (int32_t)(depth * 65536.0f);
			m_slope = (int32_t)(depth / samplesPerStep * 65536.0f);
			m_wavePos = 0;
			m_waveIndex = -1;
			m_wave = m_waveChange = 0;
			m_negative = false;
			m_feedback = p.feedback;
			m_outGain = p.outGain;
			m_sendGain = p.sendGain;
			m_status = skip ? Status::New : Status::On;
		}

		void Stop()
		{
			m_status = Status::Off;
		}

		void Process(float* lines, const Block& block, const Block* busIn, const Block* busOut)
		{
			if (m_status != Status::On)
			{
				if (m_status == Status::New)
					m_status = Status::On;
				return;
			}
			const Tables& tables = GetTables();
			const uint32_t length = m_length;
			const uint32_t limit = length << 16;
			for (int i = 0; i < block.samples; i++)
			{
				// where to read: the head that keeps the delay, moved by the wave
				uint32_t p = m_head + (uint32_t)NextWave(tables);
				if ((int32_t)p < 0)
					p += limit;
				else if (p >= limit)
					p -= limit;
				m_head += 1 << 16;
				if (m_head >= limit)
					m_head -= limit;
				const uint32_t distance = p >= m_fetch ? p - m_fetch : p + limit - m_fetch;
				const uint32_t first = m_fetch >> 16, count = distance >> 16;
				const float* coef = tables.interpolation[(distance & 0xffff) >> 9];
				m_fetch = p & ~0xffffu;

				float* line = lines;
				for (int c = 0; c < N; c++, line += length)
				{
					float* h = m_history[c];
					for (uint32_t k = count > 4 ? count - 4 : 0; k < count; k++)
					{
						h[0] = h[1];
						h[1] = h[2];
						h[2] = h[3];
						const uint32_t at = first + k;
						h[3] = line[at >= length ? at - length : at];
					}
					const float wet = h[0] * coef[0] + h[1] * coef[1] + h[2] * coef[2] + h[3] * coef[3];
					float in = (float)block.channel[c][i];
					if (busIn)
						in += (float)busIn->channel[c][i];
					line[m_write] = Quiet(in + wet * m_feedback);
					block.channel[c][i] = ToSample(wet * m_outGain);
					if (busOut)
						busOut->channel[c][i] = ToSample(wet * m_sendGain);
				}
				m_write = m_write + 1 >= length ? 0 : m_write + 1;
			}
		}

	  private:
		struct Tables
		{
			int32_t wave[128];			 // half a sine, 1.0 = 1 << 24
			float interpolation[128][4]; // for each 1/128 of a sample

			Tables()
			{
				constexpr double PI = 3.14159265358979323846;
				for (int i = 0; i < 128; i++)
					wave[i] = (int32_t)(std::sin((float)PI * (float)i / 128.0f) * (float)(1 << 24));
				// a low-pass over four samples, as a sum of cosines that was fitted to the measured answers
				constexpr double A[6] = {6827.102, 11420.067, 6196.037, 1719.531, 126.633, -2.087};
				for (int i = 0; i < 128; i++)
					for (int k = 0; k < 4; k++)
					{
						double sum = 0.0;
						for (int j = 0; j < 6; j++)
							sum += A[j] * std::cos(PI * j * (k - 1.5 - (i - 63.5) / 128.0) / 2.4);
						interpolation[i][k] = (float)(std::round(sum) / 32768.0);
					}
			}
		};

		static const Tables& GetTables()
		{
			static const Tables tables;
			return tables;
		}

		int32_t NextWave(const Tables& tables)
		{
			const int32_t index = (int32_t)(m_wavePos >> 16);
			if (index != m_waveIndex)
			{
				m_waveIndex = index;
				const int64_t here = tables.wave[index];
				m_wave = (int32_t)((here * m_depth) >> 24);
				m_waveChange = (int32_t)(((tables.wave[(index + 1) & 127] - here) * m_slope) >> 24);
			}
			else
				m_wave += m_waveChange;
			const int32_t out = m_negative ? -m_wave : m_wave;
			m_wavePos += m_waveStep;
			if (m_wavePos >= 128u << 16)
			{
				m_wavePos &= (128u << 16) - 1;
				m_negative = !m_negative;
			}
			return out;
		}

		float m_history[N][4];
		float m_feedback, m_outGain, m_sendGain;
		uint32_t m_head, m_fetch; // 16.16
		uint32_t m_length, m_write;
		uint32_t m_wavePos, m_waveStep; // 16.16
		int32_t m_waveIndex, m_wave, m_waveChange, m_depth, m_slope;
		uint8_t m_negative;
		Status m_status;
	};
} // namespace axfx
