#pragma once
// The effects for 2, 4 and 6 channels of snd_user and snduser2 (AXFXMultiCh*) and what the ones named AXFX2 share with them: lines
// of floats, the echo that crosses between the channels, and the late part of the reverb.
//
// Own code. The settings and tables are what games hear the difference of: the times and gains were measured. No Cemu headers here, so
// that ps5/tests/axfx builds on its own.
#include "AXFXEffects.h"

namespace axfx
{
	// milliseconds as samples. AXFXMultiCh* round up, AXFX2* round down from whole samples a millisecond
	inline uint32_t SamplesUp(uint32_t sampleRate, float ms)
	{
		return (uint32_t)std::ceil((float)sampleRate * ms / 1000.0);
	}

	inline uint32_t SamplesDown(uint32_t sampleRate, float ms)
	{
		return (uint32_t)std::max((float)(sampleRate / 1000) * ms, 0.0f);
	}

	// A ring of floats in the effect's memory, one longer than the longest delay
	struct Line
	{
		uint32_t offset, length, write, delay;

		// max: longest delay. Returns where the next line may start
		uint32_t Place(uint32_t at, uint32_t max)
		{
			offset = at;
			length = max + 1;
			write = 0;
			delay = max;
			return at + length;
		}

		uint32_t Max() const
		{
			return length - 1;
		}

		void SetDelay(uint32_t samples)
		{
			delay = std::min(samples, Max());
		}

		// what was written 'back' samples ago, 1 = the last one. back is 0 to length: both ends are the oldest one
		float Back(const float* memory, uint32_t back) const
		{
			const uint32_t at = write >= back ? write - back : write + length - back;
			return memory[offset + at];
		}

		// between two samples; samples + 2 has to be within the line
		float Between(const float* memory, float samples) const
		{
			const uint32_t whole = std::min((uint32_t)std::max(samples, 0.0f), Max() - 1);
			const float a = Back(memory, whole + 1), b = Back(memory, whole + 2);
			return a + (samples - (float)whole) * (b - a);
		}

		float Out(const float* memory) const
		{
			return Back(memory, delay);
		}

		void Write(float* memory, float v)
		{
			memory[offset + write] = Quiet(v);
			write = write + 1 >= length ? 0 : write + 1;
		}

		float Tick(float* memory, float v)
		{
			const uint32_t at = write >= delay ? write - delay : write + length - delay;
			Write(memory, v);
			return memory[offset + at];
		}

		float AllPass(float* memory, float v, float coef)
		{
			const float z = Out(memory);
			const float k = v - coef * z;
			Write(memory, k);
			return coef * k + z;
		}
	};

	inline bool InRange(float v, float low, float high)
	{
		return v >= low && v <= high; // not a number: no
	}

	/* the echo */

	struct CrossDelayParams
	{
		float feedback;
		float lowPass;
		float crosstalk;
		float inGain;
		float wet;
		float dry;
	};

	// Channels: left, right, then left and right surround, then center and LFE. Each comes back as echo in itself and, with crosstalk,
	// in two others; the LFE only in itself
	class CrossDelay
	{
	  public:
		static bool AreValid(const CrossDelayParams& p)
		{
			return InRange(p.feedback, 0.1f, 1.0f) && InRange(p.lowPass, 0.1f, 1.0f) && InRange(p.crosstalk, 0.1f, 1.0f) && InRange(p.inGain, 0.1f, 1.0f);
		}

		static uint32_t MemSize(int channels, uint32_t maxDelay)
		{
			return (maxDelay + 1) * channels * sizeof(float);
		}

		void Init(float* memory, int channels, uint32_t maxDelay)
		{
			m_channels = (uint8_t)channels;
			m_length = maxDelay + 1;
			m_write = 0;
			m_delay = maxDelay;
			std::memset(memory, 0, MemSize(channels, maxDelay));
		}

		// The sound in the lines stays. moveWrite: with another delay it is written elsewhere, not read elsewhere
		void SetParams(const CrossDelayParams& p, uint32_t delay, bool moveWrite)
		{
			delay = std::min(delay, m_length - 1);
			if (moveWrite)
				m_write = (m_write + m_length - m_delay + delay) % m_length;
			m_delay = delay;
			const float feedback = 0.99f * p.feedback;
			m_lfe = feedback;
			m_own = feedback * (1.0f - p.crosstalk);
			m_cross = feedback * 0.5f * p.crosstalk;
			m_lowPass = 0.95f * p.lowPass;
			m_inGain = p.inGain;
			m_wet = p.wet;
			m_dry = p.dry;
			std::memset(m_state, 0, sizeof(m_state));
		}

		int Channels() const
		{
			return m_channels;
		}

		uint32_t MaxDelay() const
		{
			return m_length - 1;
		}

		void Process(float* memory, const Block& block)
		{
			const int n = m_channels;
			for (int i = 0; i < block.samples; i++)
			{
				const uint32_t read = m_write >= m_delay ? m_write - m_delay : m_write + m_length - m_delay;
				float d[MAX_CHANNELS] = {};
				for (int c = 0; c < n; c++)
					d[c] = memory[c * m_length + read];
				float back[MAX_CHANNELS];
				if (n == 2)
				{
					back[0] = d[0] * m_own + d[1] * m_cross;
					back[1] = d[1] * m_own + d[0] * m_cross;
				}
				else if (n == 4)
				{
					const float outer = (d[0] + d[3]) * m_cross, inner = (d[1] + d[2]) * m_cross;
					back[0] = d[0] * m_own + inner;
					back[1] = d[1] * m_own + outer;
					back[2] = d[2] * m_own + outer;
					back[3] = d[3] * m_own + inner;
				}
				else
				{
					back[0] = d[0] * m_own + (d[2] + d[4]) * m_cross;
					back[1] = d[1] * m_own + (d[3] + d[4]) * m_cross;
					back[2] = d[2] * m_own + (d[0] + d[3]) * m_cross;
					back[3] = d[3] * m_own + (d[1] + d[2]) * m_cross;
					back[4] = d[4] * m_own + (d[0] + d[1]) * m_cross;
					back[5] = d[5] * m_lfe;
				}
				for (int c = 0; c < n; c++)
				{
					const float in = (float)block.channel[c][i];
					m_state[c] = Quiet((in * m_inGain + back[c]) * (1.0f - m_lowPass) + m_state[c] * m_lowPass);
					memory[c * m_length + m_write] = m_state[c];
					block.channel[c][i] = ToSample(d[c] * m_wet + in * m_dry);
				}
				m_write = m_write + 1 >= m_length ? 0 : m_write + 1;
			}
		}

	  private:
		float m_state[MAX_CHANNELS];
		float m_own, m_cross, m_lfe, m_lowPass, m_inGain, m_wet, m_dry;
		uint32_t m_length, m_write, m_delay;
		uint8_t m_channels;
	};

	/* the newer chorus: one wave for all channels */

	class WideChorus
	{
	  public:
		static uint32_t MemSize(int channels, uint32_t sampleRate)
		{
			return (SamplesUp(sampleRate, 100.0f) + 1) * channels * sizeof(float);
		}

		void Init(float* memory, int channels, uint32_t sampleRate)
		{
			m_channels = (uint8_t)channels;
			uint32_t at = 0;
			for (int c = 0; c < channels; c++)
				at = m_line[c].Place(at, SamplesUp(sampleRate, 100.0f));
			std::memset(memory, 0, at * sizeof(float));
			m_phase = 0.0f;
		}

		void SetParams(float delay, float depth, float rate, float feedback, float outGain, float sampleRate)
		{
			m_base = delay * sampleRate / 1000.0f;
			m_depth = depth;
			m_step = 6.28319f * rate / sampleRate;
			m_feedback = 0.98f * feedback;
			m_outGain = outGain;
		}

		void Process(float* memory, const Block& block)
		{
			for (int i = 0; i < block.samples; i++)
			{
				m_phase += m_step;
				if (m_phase > 6.28319f)
					m_phase -= 6.28319f;
				const float delay = (float)((double)(m_base * m_depth) * std::sin(m_phase) + m_base);
				for (int c = 0; c < m_channels; c++)
				{
					const float wet = m_line[c].Between(memory, delay);
					m_line[c].Write(memory, wet * m_feedback + (float)block.channel[c][i]);
					block.channel[c][i] = ToSample(wet * m_outGain);
				}
			}
		}

	  private:
		Line m_line[MAX_CHANNELS];
		float m_base, m_depth, m_step, m_phase, m_feedback, m_outGain;
		uint8_t m_channels;
	};

	/* the reverb */

	struct RoomParams
	{
		uint32_t earlyMode;
		uint32_t lateMode;
		float preDelay; // milliseconds
		float time;		// seconds
		float highRatio;
		float diffusion;
		float earlyLevel;
		float lateLevel;
		float inGain;
		float wet;
		float dry;
	};

	constexpr float ROOM_LINE_MS = 150.0f, ROOM_CENTER_MS = 5.0f;
	inline constexpr float ROOM_EARLY_MS[5][11] = {{0.0f, 3.5f, 2.8f, 3.9f, 2.7f, 13.4f, 7.9f, 8.4f, 9.9f, 12.0f, 12.5f},
												   {0.0f, 11.8f, 5.5f, 11.2f, 10.4f, 38.1f, 22.2f, 29.6f, 21.2f, 24.8f, 40.0f},
												   {0.0f, 41.5f, 20.5f, 41.3f, 0.0f, 29.5f, 33.8f, 45.2f, 46.8f, 0.0f, 50.0f},
												   {33.1f, 43.3f, 22.8f, 37.9f, 14.9f, 35.3f, 17.9f, 34.2f, 0.0f, 43.3f, 50.0f},
												   {}};
	// (AXFXMultiChReverb has 12.4 in place of 0.94)
	inline constexpr float ROOM_EARLY_GAIN[5][10] = {{0.7f, 0.68f, 0.7f, 0.68f, 0.7f, 0.68f, 0.7f, 0.68f, 0.68f, 0.68f},
													 {0.7f, 0.68f, 0.7f, 0.68f, 0.7f, 0.68f, 0.68f, 0.68f, 0.68f, 0.68f},
													 {0.5f, 0.7f, 0.7f, 0.68f, 0.5f, 0.68f, 0.68f, 0.7f, 0.68f, 0.0f},
													 {0.93f, 0.92f, 0.87f, 0.86f, 0.94f, 0.81f, 0.8f, 0.77f, 0.76f, 0.65f},
													 {}};
	inline constexpr float ROOM_COMB_MS[5][4] = {{53.9533f, 79.1926f, 116.2388f, 130.6153f}, {53.9533f, 79.1926f, 116.2388f, 170.6153f}, {5.0f, 10.0f, 5.0f, 10.0f}, {47.03f, 71.0f, 103.0f, 170.0f}, {53.9533f, 79.1926f, 116.2388f, 170.6153f}};
	inline constexpr float ROOM_ALL_PASS_MS[5][4] = {{7.0f, 9.0f, 13.0f, 17.0f}, {7.0f, 9.0f, 13.0f, 17.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {7.0f, 7.0f, 13.0f, 9.0f}, {7.0f, 9.0f, 13.0f, 17.0f}};
	constexpr int ROOM_LONGEST = 4; // the late mode with the longest lines, which the memory is for

	inline bool AreValid(const RoomParams& p)
	{
		return p.earlyMode <= 4 && p.lateMode <= 4 && InRange(p.preDelay, 0.0f, 100.0f) && InRange(p.time, 0.1f, 20.0f) && InRange(p.highRatio, 0.1f, 1.0f) &&
			   InRange(p.diffusion, 0.0f, 1.0f) && InRange(p.earlyLevel, 0.0f, 1.0f) && InRange(p.lateLevel, 0.0f, 1.0f) && InRange(p.inGain, 0.0f, 1.0f) &&
			   InRange(p.wet, 0.0f, 1.0f) && InRange(p.dry, 0.0f, 1.0f);
	}

	using SamplesFunction = uint32_t (*)(uint32_t sampleRate, float ms);

	// Four combs with a low-pass each, that feed one another through an all-pass
	class LateRoom
	{
	  public:
		static uint32_t Length(uint32_t sampleRate, SamplesFunction samples)
		{
			uint32_t length = 0;
			for (int i = 0; i < 4; i++)
				length += samples(sampleRate, ROOM_COMB_MS[ROOM_LONGEST][i]) + samples(sampleRate, ROOM_ALL_PASS_MS[ROOM_LONGEST][i]) + 2;
			return length;
		}

		uint32_t Place(uint32_t at, uint32_t sampleRate, SamplesFunction samples)
		{
			for (int i = 0; i < 4; i++)
			{
				at = m_comb[i].Place(at, samples(sampleRate, ROOM_COMB_MS[ROOM_LONGEST][i]));
				at = m_allPass[i].Place(at, samples(sampleRate, ROOM_ALL_PASS_MS[ROOM_LONGEST][i]));
			}
			return at;
		}

		void SetParams(const RoomParams& p, uint32_t sampleRate, SamplesFunction samples)
		{
			m_coef = 0.6f * (1.0f - p.diffusion);
			const double cosw = std::cos(31415.9 / sampleRate); // the high frequencies are those from 5 kHz
			for (int i = 0; i < 4; i++)
			{
				m_comb[i].SetDelay(samples(sampleRate, ROOM_COMB_MS[p.lateMode][i]));
				m_allPass[i].SetDelay(samples(sampleRate, ROOM_ALL_PASS_MS[p.lateMode][i]));
				// -60 dB after p.time
				const double exponent = -3.0 * (m_comb[i].delay + m_allPass[i].delay) / ((double)p.time * sampleRate);
				double a = 0.0;
				if (p.highRatio != 1.0f)
				{
					const double high = std::pow(10.0, 2.0 * exponent * (1.0 / p.highRatio - 1.0));
					const double q = 2.0 - 2.0 * high * cosw, r = 1.0 - high;
					if (r > 0.0)
						a = (q - std::sqrt(std::max(q * q - 4.0 * r * r, 0.0))) / (2.0 * r);
				}
				m_a[i] = (float)a;
				m_b[i] = (float)(std::pow(10.0, exponent) * (1.0 - a) * 0.7071);
				m_state[i] = 0.0f;
			}
		}

		void Combs(const float* memory, float (&s)[4])
		{
			for (int i = 0; i < 4; i++)
				s[i] = m_state[i] = Quiet(m_a[i] * m_state[i] + m_b[i] * m_comb[i].Out(memory));
		}

		void Feed(float* memory, const float (&in)[4], float (&out)[4])
		{
			for (int i = 0; i < 4; i++)
			{
				out[i] = m_allPass[i].AllPass(memory, in[i], m_coef);
				m_comb[i].Write(memory, out[i]);
			}
		}

	  private:
		Line m_comb[4], m_allPass[4];
		float m_a[4], m_b[4], m_state[4], m_coef;
	};

	// a tap of the early reflections: from which channel's line, with which time and gain
	struct RoomTap
	{
		uint8_t out, line, tap;
	};

	enum class RoomMode : uint8_t
	{
		Six = 1,	// all six channels mixed into one line
		Two = 2,	// a line for each
		Four = 3,	// a line for each
		SixFour = 4 // center and LFE mixed into the lines of the four others
	};

	class MultiChReverb
	{
	  public:
		static int Channels(RoomMode mode)
		{
			return mode == RoomMode::Two ? 2 : mode == RoomMode::Four ? 4 : 6;
		}

		static int Lines(RoomMode mode)
		{
			return mode == RoomMode::Six ? 1 : mode == RoomMode::Two ? 2 : 4;
		}

		static bool HasCenter(RoomMode mode)
		{
			return mode == RoomMode::Six || mode == RoomMode::SixFour;
		}

		static uint32_t MemSize(RoomMode mode, uint32_t sampleRate)
		{
			uint32_t length = LateRoom::Length(sampleRate, SamplesUp) + Lines(mode) * (SamplesUp(sampleRate, ROOM_LINE_MS) + 1);
			if (HasCenter(mode))
				length += SamplesUp(sampleRate, ROOM_CENTER_MS) + 1;
			return length * sizeof(float);
		}

		void Init(float* memory, RoomMode mode, uint32_t sampleRate)
		{
			m_mode = mode;
			uint32_t at = 0;
			for (int c = 0; c < Lines(mode); c++)
				at = m_line[c].Place(at, SamplesUp(sampleRate, ROOM_LINE_MS));
			if (HasCenter(mode))
				at = m_center.Place(at, SamplesUp(sampleRate, ROOM_CENTER_MS));
			at = m_late.Place(at, sampleRate, SamplesUp);
			m_length = at;
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_length * sizeof(float));
		}

		RoomMode Mode() const
		{
			return m_mode;
		}

		// plain: without what is special for two channels, as AXFXReverbSettingsUpdate does it
		void SetParams(const RoomParams& p, uint32_t sampleRate, bool plain)
		{
			for (int i = 0; i < 10; i++)
			{
				m_tap[i] = std::min(SamplesUp(sampleRate, p.preDelay + ROOM_EARLY_MS[p.earlyMode][i]), m_line[0].Max());
				m_gain[i] = (p.earlyMode == 3 && i == 4 ? 12.4f : ROOM_EARLY_GAIN[p.earlyMode][i]) * p.earlyLevel;
				if (m_mode == RoomMode::Two && !plain && (i == 4 || i == 5))
					m_gain[i] *= 0.5f;
			}
			m_lateTap = std::min(SamplesUp(sampleRate, p.preDelay + ROOM_EARLY_MS[0][10]), m_line[0].Max());
			m_lateLevel = p.lateLevel;
			m_inGain = p.inGain;
			m_wet = p.wet;
			m_dry = p.dry;
			m_late.SetParams(p, sampleRate, SamplesUp);
		}

		void Process(float* memory, const Block& block)
		{
			static constexpr RoomTap SIX[] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 2}, {1, 0, 3}, {2, 0, 6}, {2, 0, 7}, {3, 0, 8}, {3, 0, 9}, {4, 0, 4}, {4, 0, 5}};
			static constexpr RoomTap TWO[] = {{0, 0, 0}, {0, 0, 1}, {0, 0, 4}, {0, 0, 5}, {0, 0, 6}, {0, 0, 7}, {1, 1, 2}, {1, 1, 3}, {1, 1, 4}, {1, 1, 5}, {1, 1, 8}, {1, 1, 9}};
			static constexpr RoomTap FOUR[] = {{0, 0, 0}, {0, 0, 3}, {0, 0, 8}, {0, 1, 2}, {0, 2, 4}, {0, 3, 5}, {1, 0, 1}, {1, 1, 0}, {1, 1, 3}, {1, 1, 9}, {1, 2, 6}, {1, 3, 8}, {2, 0, 4}, {2, 1, 5}, {2, 2, 0}, {2, 2, 8}, {2, 2, 7}, {2, 3, 3}, {3, 0, 6}, {3, 1, 7}, {3, 2, 2}, {3, 3, 1}, {3, 3, 4}, {3, 3, 9}};
			switch (m_mode)
			{
			case RoomMode::Six: Run<RoomMode::Six>(memory, block, SIX); break;
			case RoomMode::Two: Run<RoomMode::Two>(memory, block, TWO); break;
			case RoomMode::Four: Run<RoomMode::Four>(memory, block, FOUR); break;
			case RoomMode::SixFour: Run<RoomMode::SixFour>(memory, block, FOUR); break;
			}
		}

	  private:
		template<RoomMode MODE, size_t TAPS>
		void Run(float* memory, const Block& block, const RoomTap (&taps)[TAPS])
		{
			const int channels = Channels(MODE), lines = Lines(MODE);
			for (int i = 0; i < block.samples; i++)
			{
				float x[MAX_CHANNELS] = {}, in[4] = {};
				for (int c = 0; c < channels; c++)
					x[c] = (float)block.channel[c][i];
				if (MODE == RoomMode::Six)
					in[0] = x[0] + x[1] + x[2] + x[3] + x[4] + x[5];
				else
					for (int c = 0; c < lines; c++)
						in[c] = x[c];
				if (MODE == RoomMode::SixFour)
				{
					in[0] += 0.5f * x[4] + 0.25f * x[5];
					in[1] += 0.5f * x[4] + 0.25f * x[5];
					in[2] += 0.25f * x[5];
					in[3] += 0.25f * x[5];
				}
				float early[5] = {};
				for (const RoomTap& t : taps)
					early[t.out] += m_line[t.line].Back(memory, m_tap[t.tap] + 1) * m_gain[t.tap];
				for (int c = 0; c < lines; c++)
					m_line[c].Write(memory, in[c] * m_inGain);

				float pre[4], s[4], o[4];
				for (int c = 0; c < 4; c++)
					pre[c] = c < lines ? m_line[c].Back(memory, m_lateTap + 1) * m_lateLevel : pre[c - lines];
				m_late.Combs(memory, s);
				float wet[MAX_CHANNELS] = {};
				if (MODE == RoomMode::Two)
				{
					m_late.Feed(memory, {pre[0] + s[0], pre[1] - s[1], pre[2] + s[1] - s[2], pre[3] + s[0] - s[3]}, o);
					wet[0] = early[0] + o[0] + o[2];
					wet[1] = early[1] + o[1] + o[3];
				}
				else
				{
					m_late.Feed(memory, {pre[0] + s[0], pre[1] - s[1], pre[2] + s[0] - s[3], pre[3] + s[1] - s[2]}, o);
					for (int c = 0; c < 4; c++)
						wet[c] = early[c] + o[c];
				}
				if (HasCenter(MODE))
				{
					const float y = m_center.Tick(memory, 0.5f * (o[2] - o[3]));
					const float all = early[0] + early[1] + early[2] + early[3];
					wet[4] = early[4] + y;
					wet[5] = (MODE == RoomMode::Six ? 0.2f * (all + early[4]) : all) + o[3];
				}
				for (int c = 0; c < channels; c++)
					block.channel[c][i] = ToSample(x[c] * m_dry + wet[c] * m_wet);
			}
		}

		LateRoom m_late;
		Line m_line[4], m_center;
		uint32_t m_tap[10], m_lateTap, m_length;
		float m_gain[10], m_lateLevel, m_inGain, m_wet, m_dry;
		RoomMode m_mode;
	};

	// the five rooms of AXFX*ReverbParametersPreset
	inline bool RoomPreset(uint32_t number, RoomParams& p)
	{
		static constexpr RoomParams PRESETS[5] = {{0, 0, 4.6f, 1.0f, 0.2f, 0.0f, 0.7f, 0.5f, 0.5f, 1.0f, 0.4f},
												  {1, 0, 9.2f, 1.7f, 0.3f, 0.0f, 0.7f, 0.7f, 0.5f, 1.0f, 0.4f},
												  {2, 1, 5.8f, 2.2f, 0.8f, 0.2f, 0.4f, 0.7f, 0.5f, 1.0f, 0.4f},
												  {3, 3, 90.0f, 12.0f, 0.65f, 1.0f, 0.2f, 0.5f, 0.2f, 1.0f, 0.4f},
												  {4, 2, 6.0f, 1.1f, 0.3f, 0.0f, 0.0f, 0.6f, 0.3f, 1.0f, 0.4f}};
		if (number < 1 || number > 5)
		{
			p = {0, 0, 0.0f, 0.1f, 0.1f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
			return false;
		}
		p = PRESETS[number - 1];
		return true;
	}
} // namespace axfx
