#pragma once
// The AXFX2* effects of snduser2, for 2, 4 and 6 channels: chorus, flanger, pitch shift, echo, compressor, overdrive and two reverbs.
//
// Own code; the ranges, constants and tables are what the settings mean to a game, and were measured. No Cemu headers here, so that
// ps5/tests/axfx builds on its own.
#include "AXFXMultiCh.h"

namespace axfx
{
	constexpr float TWO_PI = 6.2831853f;

	inline float FromDecibel(float db)
	{
		return std::pow(10.0f, db / 20.0f);
	}

	/* chorus: a wave for each channel, apart by the phase */

	struct Chorus2Params
	{
		float delay; // in samples, whatever the name of the setting promises
		float depth;
		float rate; // Hz
		float phase;
		float feedback;
		float wet;
		float dry;
	};

	class Chorus2
	{
	  public:
		static bool AreValid(const Chorus2Params& p)
		{
			return InRange(p.delay, 1.0f, 50.0f) && InRange(p.depth, 0.1f, 1.0f) && InRange(p.rate, 0.1f, 2.0f) && InRange(p.phase, 0.0f, 1.0f) &&
				   InRange(p.feedback, 0.1f, 1.0f) && InRange(p.wet, 0.0f, 1.0f) && InRange(p.dry, 0.0f, 1.0f);
		}

		static uint32_t MemSize(int voices, uint32_t sampleRate)
		{
			return voices * (SamplesDown(sampleRate, 97.5f) + 1) * sizeof(float);
		}

		void Init(float* memory, int voices, uint32_t sampleRate)
		{
			m_voices = (uint8_t)voices;
			uint32_t at = 0;
			for (int c = 0; c < voices; c++)
				at = m_line[c].Place(at, SamplesDown(sampleRate, 97.5f));
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_voices * m_line[0].length * sizeof(float));
		}

		int Voices() const
		{
			return m_voices;
		}

		void SetParams(const Chorus2Params& p, uint32_t sampleRate)
		{
			m_delay = p.delay;
			m_swing = 0.95f * p.depth * m_delay;
			m_feedback = 0.98f * p.feedback;
			m_wet = p.wet * (1.0f - 0.7f * m_feedback * m_feedback);
			m_dry = p.dry;
			m_step = TWO_PI * p.rate / (float)sampleRate;
			for (int c = 0; c < m_voices; c++)
				m_phase[c] = (float)c * (p.phase * (float)(TWO_PI / (float)m_voices));
		}

		void Process(float* memory, const Block& block)
		{
			for (int c = 0; c < m_voices; c++)
				for (int i = 0; i < block.samples; i++)
				{
					m_phase[c] += m_step;
					if (m_phase[c] > TWO_PI)
						m_phase[c] -= TWO_PI;
					const float in = (float)block.channel[c][i];
					const float t = m_line[c].Between(memory, (float)((double)m_swing * std::sin(m_phase[c]) + m_delay));
					m_line[c].Write(memory, in + m_feedback * t);
					block.channel[c][i] = ToSample(in * m_dry + t * m_wet);
				}
		}

	  private:
		Line m_line[5];
		float m_phase[5], m_step, m_delay, m_swing, m_feedback, m_wet, m_dry;
		uint8_t m_voices;
	};

	/* flanger: one wave for all channels */

	struct FlangerParams
	{
		float delay; // milliseconds
		float depth;
		float rate; // Hz
		float feedback;
		float blend;
		float wet;
		float dry;
	};

	class Flanger
	{
	  public:
		static bool AreValid(const FlangerParams& p)
		{
			return InRange(p.delay, 0.1f, 7.0f) && InRange(p.depth, 0.1f, 1.0f) && InRange(p.rate, 0.1f, 10.0f) && InRange(p.feedback, -1.0f, 1.0f) &&
				   InRange(p.blend, 0.0f, 1.0f) && InRange(p.wet, 0.0f, 1.0f) && InRange(p.dry, 0.0f, 1.0f);
		}

		static uint32_t MemSize(int voices, uint32_t sampleRate)
		{
			return voices * (SamplesDown(sampleRate, 14.5f) + 1) * sizeof(float);
		}

		void Init(float* memory, int voices, uint32_t sampleRate)
		{
			m_voices = (uint8_t)voices;
			uint32_t at = 0;
			for (int c = 0; c < voices; c++)
				at = m_line[c].Place(at, SamplesDown(sampleRate, 14.5f));
			m_phase = 0.0f;
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_voices * m_line[0].length * sizeof(float));
		}

		int Voices() const
		{
			return m_voices;
		}

		void SetParams(const FlangerParams& p, uint32_t sampleRate)
		{
			m_scale = (float)sampleRate / 1000.0f;
			m_delay = p.delay;
			m_depth = p.depth;
			m_step = TWO_PI * p.rate / (float)sampleRate;
			m_feedback = 0.95f * p.feedback;
			const float trim = 1.0f - 0.7f * m_feedback * m_feedback;
			m_tapGain = 0.7f * trim;
			m_inGain = p.blend * trim;
			m_wet = p.wet;
			m_dry = p.dry;
		}

		void Process(float* memory, const Block& block)
		{
			for (int i = 0; i < block.samples; i++)
			{
				m_phase += m_step;
				if (m_phase > TWO_PI)
					m_phase -= TWO_PI;
				const float delay = (float)(((double)m_delay * ((double)(m_depth * std::sin(m_phase)) + 1.0) + 0.5) * m_scale);
				for (int c = 0; c < m_voices; c++)
				{
					const float in = (float)block.channel[c][i];
					const float t = m_line[c].Between(memory, delay);
					const float w = in + m_feedback * t;
					m_line[c].Write(memory, w);
					block.channel[c][i] = ToSample((t * m_tapGain + w * m_inGain) * m_wet + in * m_dry);
				}
				if (m_voices == 5) // the LFE has no line
					block.channel[5][i] = ToSample((float)block.channel[5][i] * m_wet + (float)block.channel[5][i] * m_dry);
			}
		}

	  private:
		Line m_line[5];
		float m_phase, m_step, m_scale, m_delay, m_depth, m_feedback, m_tapGain, m_inGain, m_wet, m_dry;
		uint8_t m_voices;
	};

	/* pitch shift: three heads that move along the line, each heard while it is away from the ends */

	class PitchShift
	{
	  public:
		static bool AreValid(float semitones, float wet, float dry)
		{
			return InRange(semitones, -24.0f, 24.0f) && InRange(wet, 0.0f, 2.0f) && InRange(dry, 0.0f, 2.0f);
		}

		static uint32_t MemSize(int channels, uint32_t sampleRate)
		{
			return channels * (SamplesDown(sampleRate, 50.0f) + 1) * sizeof(float);
		}

		void Init(float* memory, int channels, uint32_t sampleRate)
		{
			m_channels = (uint8_t)channels;
			uint32_t at = 0;
			for (int c = 0; c < channels; c++)
				at = m_line[c].Place(at, SamplesDown(sampleRate, 50.0f));
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_channels * m_line[0].length * sizeof(float));
		}

		int Channels() const
		{
			return m_channels;
		}

		void SetParams(float semitones, float wet, float dry)
		{
			m_range = (float)(m_line[0].Max() - 2);
			m_turn = TWO_PI / m_range;
			for (int h = 0; h < 3; h++)
				m_head[h] = (float)(1.0 + h * (double)m_range / 3.0);
			m_step = (float)(1.0 - std::pow(2.0f, (float)(semitones / 12.0)));
			m_wet = wet;
			m_dry = dry;
		}

		void Process(float* memory, const Block& block)
		{
			for (int i = 0; i < block.samples; i++)
			{
				float gain[3];
				for (int h = 0; h < 3; h++)
				{
					m_head[h] += m_step;
					if (m_head[h] > m_range)
						m_head[h] -= m_range;
					if (m_head[h] < 0.0f)
						m_head[h] += m_range;
					gain[h] = (1.0f - (float)std::cos((double)(m_head[h] * m_turn))) / 3.0f;
				}
				for (int c = 0; c < m_channels; c++)
				{
					const float in = (float)block.channel[c][i];
					float sum = 0.0f;
					for (int h = 0; h < 3; h++)
						sum += gain[h] * m_line[c].Between(memory, m_head[h] + 1.0f);
					m_line[c].Write(memory, in);
					block.channel[c][i] = ToSample(sum * m_wet + in * m_dry);
				}
			}
		}

	  private:
		Line m_line[MAX_CHANNELS];
		float m_head[3], m_range, m_turn, m_step, m_wet, m_dry;
		uint8_t m_channels;
	};

	/* compressor: one gain for all channels, from how loud they are together */

	struct CompressorParams
	{
		float threshold; // dB
		float ratio;
		float attack; // milliseconds
		float release;
		bool makeUp;
		float gain; // dB
	};

	class Compressor
	{
	  public:
		static bool AreValid(const CompressorParams& p)
		{
			return InRange(p.threshold, -50.0f, 0.0f) && InRange(p.ratio, 1.0f, 30.0f) && InRange(p.attack, 1.0f, 1000.0f) && InRange(p.release, 1.0f, 5000.0f) && InRange(p.gain, -30.0f, 10.0f);
		}

		void Init(int channels, uint32_t sampleRate)
		{
			m_channels = (uint8_t)channels;
			m_average = 1.0f - std::exp(-2.2f / (0.05f * (float)sampleRate));
			m_level = 0.0f;
			m_last = m_gain = 1.0f;
		}

		int Channels() const
		{
			return m_channels;
		}

		void SetParams(const CompressorParams& p, uint32_t sampleRate)
		{
			m_threshold = p.threshold;
			m_slope = 1.0f / p.ratio - 1.0f;
			m_attack = 1.0f - std::exp(-2200.0f / (p.attack * (float)sampleRate));
			m_release = 1.0f - std::exp(-2200.0f / (p.release * (float)sampleRate));
			m_total = FromDecibel(p.gain + (p.makeUp ? 0.5f * p.threshold * m_slope - 3.0f : 0.0f));
			m_coef = m_attack;
		}

		void Process(const Block& block)
		{
			constexpr float KNEE = 3.0f; // dB, half of it on each side of the threshold
			for (int i = 0; i < block.samples; i++)
			{
				float power = 0.0f;
				for (int c = 0; c < m_channels; c++)
				{
					const float x = (float)block.channel[c][i] / 32768.0f;
					power += x * x;
				}
				m_level = Quiet(m_level + (power / (float)m_channels - m_level) * m_average);
				const float over = (m_level < 1e-10f ? -100.0f : 10.0f * std::log10(m_level)) - m_threshold;
				float target = 1.0f;
				if (over >= KNEE / 2.0f)
					target = FromDecibel(m_slope * over);
				else if (over >= -KNEE / 2.0f)
					target = FromDecibel(m_slope * (over + KNEE / 2.0f) * (over + KNEE / 2.0f) / (2.0f * KNEE));

				// a small change keeps the speed
				const float change = m_last - target;
				if (std::fabs(change) > 0.08f)
				{
					m_coef = change > 0.0f ? m_attack : m_release;
					m_last = target;
				}
				else if (std::fabs(m_gain - target) < 1.0f)
					m_last = target;
				m_gain += (target - m_gain) * m_coef;
				for (int c = 0; c < m_channels; c++)
					block.channel[c][i] = ToSample((float)block.channel[c][i] * (m_gain * m_total));
			}
		}

	  private:
		float m_threshold, m_slope, m_attack, m_release, m_total, m_average, m_level, m_last, m_gain, m_coef;
		uint8_t m_channels;
	};

	/* overdrive: three ways to clip, then a shelf for the tone */

	struct OverdriveParams
	{
		float drive; // dB
		uint32_t type;
		float level; // dB
		float tone;
		float dry;
	};

	class Overdrive
	{
	  public:
		static bool AreValid(const OverdriveParams& p)
		{
			return InRange(p.drive, -30.0f, 30.0f) && p.type <= 2 && InRange(p.level, -30.0f, 10.0f) && InRange(p.tone, -1.0f, 1.0f) && InRange(p.dry, 0.0f, 2.0f);
		}

		void Init(int voices)
		{
			m_voices = (uint8_t)voices;
			std::memset(m_in, 0, sizeof(m_in));
			std::memset(m_out, 0, sizeof(m_out));
		}

		int Voices() const
		{
			return m_voices;
		}

		void SetParams(const OverdriveParams& p, uint32_t sampleRate)
		{
			m_drive = FromDecibel(p.drive);
			m_level = FromDecibel(p.level);
			m_type = (uint8_t)p.type;
			m_dry = p.dry;
			const float high = FromDecibel(p.tone * 12.0f);
			const float c = 1.0f / std::tan(3141.59f / (float)sampleRate); // 1 kHz
			m_b0 = (high * c + 1.0f) / (c + high);
			m_b1 = (1.0f - high * c) / (c + high);
			m_a = (c - high) / (c + high);
		}

		void Process(const Block& block)
		{
			for (int c = 0; c < m_voices; c++)
				for (int i = 0; i < block.samples; i++)
				{
					const float in = (float)block.channel[c][i];
					const float y = Clip(in / 32768.0f * m_drive);
					const float o = y * m_b0 + m_in[c] * m_b1 + m_out[c] * m_a;
					m_in[c] = y;
					m_out[c] = Quiet(o);
					block.channel[c][i] = ToSample(32768.0f * o * m_level + in * m_dry);
				}
			if (m_voices == 5) // the LFE only gets louder
				for (int i = 0; i < block.samples; i++)
					block.channel[5][i] = ToSample((float)block.channel[5][i] * (m_drive * m_level + m_dry));
		}

	  private:
		float Clip(float x) const
		{
			constexpr float FULL = 2.0f / 3.0f;
			if (m_type == 0)
				return x > 1.0f ? FULL : x < -1.0f ? -FULL : x - x * x * x / 3.0f;
			if (m_type == 1)
				return 0.6366f * FULL * std::atan(7.0f * x);
			return x > 0.5f ? FULL : x < -0.5f ? -FULL : 4.0f / 3.0f * x;
		}

		float m_in[5], m_out[5];
		float m_drive, m_level, m_dry, m_b0, m_b1, m_a;
		uint8_t m_type, m_voices;
	};

	/* the two reverbs: one line for all channels */

	enum class Reverb2Mode : uint8_t
	{
		Two = 2,
		Four = 4,
		Six = 6
	};

	class Reverb2
	{
	  public:
		static uint32_t MemSize(Reverb2Mode mode, uint32_t sampleRate)
		{
			uint32_t length = LateRoom::Length(sampleRate, SamplesDown) + SamplesDown(sampleRate, ROOM_LINE_MS) + 1;
			if (mode == Reverb2Mode::Six)
				length += SamplesDown(sampleRate, ROOM_CENTER_MS) + 1;
			return length * sizeof(float);
		}

		void Init(float* memory, Reverb2Mode mode, uint32_t sampleRate)
		{
			m_mode = mode;
			uint32_t at = m_line.Place(0, SamplesDown(sampleRate, ROOM_LINE_MS));
			if (mode == Reverb2Mode::Six)
				at = m_center.Place(at, SamplesDown(sampleRate, ROOM_CENTER_MS));
			m_length = m_late.Place(at, sampleRate, SamplesDown);
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_length * sizeof(float));
		}

		Reverb2Mode Mode() const
		{
			return m_mode;
		}

		// SetParams leaves these, as the library does: a game can choose them only when it starts the effect
		void SetMix(float wet, float dry)
		{
			m_wet = wet;
			m_dry = dry;
		}

		void SetParams(const RoomParams& p, uint32_t sampleRate)
		{
			for (int i = 0; i < 10; i++)
			{
				m_tap[i] = std::min(SamplesDown(sampleRate, p.preDelay + ROOM_EARLY_MS[p.earlyMode][i]), m_line.Max());
				m_gain[i] = ROOM_EARLY_GAIN[p.earlyMode][i] * p.earlyLevel;
				if (m_mode == Reverb2Mode::Two && (i == 4 || i == 5))
					m_gain[i] *= 0.5f;
			}
			m_lateTap = std::min(SamplesDown(sampleRate, p.preDelay + ROOM_EARLY_MS[0][10]), m_line.Max());
			m_lateLevel = p.lateLevel;
			m_inGain = p.inGain;
			m_late.SetParams(p, sampleRate, SamplesDown);
		}

		void Process(float* memory, const Block& block)
		{
			// out: 0 to 3 the corners, 4 the center
			static constexpr uint8_t TWO[10] = {0, 0, 1, 1, 0, 1, 0, 0, 1, 1}, FOUR[10] = {0, 0, 1, 1, 0, 1, 2, 2, 3, 3}, SIX[10] = {0, 0, 1, 1, 4, 4, 2, 2, 3, 3};
			const uint8_t* to = m_mode == Reverb2Mode::Two ? TWO : m_mode == Reverb2Mode::Four ? FOUR : SIX;
			const int channels = (int)m_mode;
			for (int i = 0; i < block.samples; i++)
			{
				float in = 0.0f;
				for (int c = 0; c < channels; c++)
					in += (float)block.channel[c][i];
				float early[5] = {};
				for (int t = 0; t < 10; t++)
					early[to[t]] += m_line.Back(memory, m_tap[t] + 1) * m_gain[t];
				m_line.Write(memory, in * m_inGain);
				const float pre = m_line.Back(memory, m_lateTap + 1) * m_lateLevel;
				float s[4], o[4], wet[MAX_CHANNELS];
				m_late.Combs(memory, s);
				m_late.Feed(memory, {pre + s[1] + s[2], pre - (s[0] + s[3]), pre + s[0] - s[3], pre + s[1] - s[2]}, o);
				if (m_mode == Reverb2Mode::Two)
				{
					wet[0] = early[0] + o[0] + o[2];
					wet[1] = early[1] + o[1] + o[3];
				}
				else
					for (int c = 0; c < 4; c++)
						wet[c] = early[c] + o[c];
				if (m_mode == Reverb2Mode::Six)
				{
					wet[4] = early[4] + m_center.Tick(memory, 0.5f * (o[2] - o[3]));
					wet[5] = 0.2f * (early[0] + early[1] + early[2] + early[3] + early[4]) + o[3];
				}
				for (int c = 0; c < channels; c++)
					block.channel[c][i] = ToSample(wet[c] * m_wet + (float)block.channel[c][i] * m_dry);
			}
		}

	  private:
		LateRoom m_late;
		Line m_line, m_center;
		uint32_t m_tap[10], m_lateTap, m_length;
		float m_gain[10], m_lateLevel, m_inGain, m_wet, m_dry;
		Reverb2Mode m_mode;
	};

	// The settings of the I3DL2 guideline: levels in hundredths of a decibel, times in seconds
	struct I3dl2Params
	{
		int32_t room;
		int32_t roomHigh;
		float decay;
		float highRatio;
		int32_t reflections;
		float reflectionsDelay;
		int32_t reverb;
		float reverbDelay;
		float diffusion; // percent
		float density;
		float highFrequency; // Hz
		float wet;
		float dry;
	};

	class ReverbI3dl2
	{
	  public:
		static constexpr float LINE_MS = 400.0f;
		static constexpr float COMB_MAX_MS[4] = {45.7042f, 82.7817f, 149.9383f, 271.5758f};
		static constexpr float ALL_PASS_MS[2][4] = {{17.0f, 13.0f, 9.0f, 7.0f}, {19.0f, 11.0f, 10.0f, 6.0f}};

		static bool AreValid(const I3dl2Params& p)
		{
			return p.room >= -10000 && p.room <= 0 && p.roomHigh >= -10000 && p.roomHigh <= 0 && InRange(p.decay, 0.1f, 20.0f) && InRange(p.highRatio, 0.1f, 2.0f) &&
				   p.reflections >= -10000 && p.reflections <= 10000 && InRange(p.reflectionsDelay, 0.0f, 0.3f) && p.reverb >= -10000 && p.reverb <= 20000 &&
				   InRange(p.reverbDelay, 0.0f, 0.1f) && InRange(p.diffusion, 0.0f, 100.0f) && InRange(p.density, 0.0f, 100.0f) &&
				   InRange(p.highFrequency, 20.0f, 20000.0f) && InRange(p.wet, 0.0f, 1.0f) && InRange(p.dry, 0.0f, 1.0f);
		}

		static uint32_t MemSize(Reverb2Mode mode, uint32_t sampleRate)
		{
			uint32_t length = SamplesDown(sampleRate, LINE_MS) + 1;
			for (int i = 0; i < 4; i++)
				length += SamplesDown(sampleRate, COMB_MAX_MS[i]) + SamplesDown(sampleRate, ALL_PASS_MS[0][i]) + SamplesDown(sampleRate, ALL_PASS_MS[1][i]) + 3;
			if (mode == Reverb2Mode::Six)
				length += SamplesDown(sampleRate, ROOM_CENTER_MS) + 1;
			return length * sizeof(float);
		}

		void Init(float* memory, Reverb2Mode mode, uint32_t sampleRate)
		{
			m_mode = mode;
			uint32_t at = m_line.Place(0, SamplesDown(sampleRate, LINE_MS));
			if (mode == Reverb2Mode::Six)
				at = m_center.Place(at, SamplesDown(sampleRate, ROOM_CENTER_MS));
			for (int i = 0; i < 4; i++)
			{
				at = m_comb[i].Place(at, SamplesDown(sampleRate, COMB_MAX_MS[i]));
				at = m_allPass[0][i].Place(at, SamplesDown(sampleRate, ALL_PASS_MS[0][i]));
				at = m_allPass[1][i].Place(at, SamplesDown(sampleRate, ALL_PASS_MS[1][i]));
			}
			m_length = at;
			Clear(memory);
		}

		void Clear(float* memory)
		{
			std::memset(memory, 0, m_length * sizeof(float));
			m_inState = 0.0f;
			std::memset(m_state, 0, sizeof(m_state));
		}

		Reverb2Mode Mode() const
		{
			return m_mode;
		}

		// Starts with an empty input line, the lines of the late part keep their sound
		void SetParams(float* memory, const I3dl2Params& p, uint32_t sampleRate)
		{
			std::memset(memory, 0, m_line.length * sizeof(float));
			m_inState = 0.0f;
			std::memset(m_state, 0, sizeof(m_state));
			// where the reflections lie between the first one and the start of the reverb, and how loud
			static constexpr float TAP[TAPS] = {0.017136f, 0.059154f, 0.161733f, 0.390186f, 0.425262f, 0.455411f, 0.689737f, 0.74591f, 0.833844f, 0.859502f,
												0.0f, 0.075024f, 0.168788f, 0.299901f, 0.337443f, 0.371903f, 0.599011f, 0.716741f, 0.817859f, 0.851664f};
			static constexpr float GAIN[TAPS] = {0.670958f, 0.610273f, 1.0f, 0.356801f, 0.683607f, 0.659781f, 0.519391f, 0.24712f, 0.459452f, 0.450214f,
												 0.641963f, 0.54879f, 0.929252f, 0.382704f, 0.728672f, 0.697942f, 0.546396f, 0.245628f, 0.452136f, 0.440424f};
			static constexpr float COMB_MIN_MS[4] = {5.0f, 6.0f, 13.0f, 14.0f};
			const float reflections = Level(p.room + p.reflections);
			m_lateLevel = Level(p.room + p.reverb);
			m_lateTap = std::min(SamplesDown(sampleRate, 1000.0f * (p.reflectionsDelay + p.reverbDelay)), m_line.Max());
			const float first = 1000.0f * p.reflectionsDelay, span = 1000.0f * (0.8f * p.reverbDelay + 0.02f);
			for (int i = 0; i < TAPS; i++)
			{
				m_tap[i] = std::min(SamplesDown(sampleRate, first + span * TAP[i]), m_line.Max());
				m_gain[i] = GAIN[i] * reflections;
			}

			// roomHigh at highFrequency
			const float high = std::pow(10.0f, (float)(p.roomHigh / 2000.0));
			m_inA = 0.0f;
			if (high < 1.0f)
			{
				const float turn = (float)std::cos(6.28318 * p.highFrequency / sampleRate), r = 1.0f - high;
				const float q = (float)(2.0 - (double)(2.0f * high) * turn);
				m_inA = (float)(((double)q - std::sqrt(std::max((double)(q * q) - 4.0 * r * r, 0.0))) / (2.0 * r));
			}

			m_coef[0] = 0.6f * p.diffusion * 0.01f;
			m_coef[1] = -0.9f * m_coef[0];
			const double t = 1.0 / std::tan(3.14159 * 0.5 * p.highFrequency / sampleRate);
			for (int i = 0; i < 4; i++)
			{
				m_comb[i].SetDelay(SamplesDown(sampleRate, COMB_MIN_MS[i] + p.density / 100.0f * (COMB_MAX_MS[i] - COMB_MIN_MS[i])));
				// how many dB are lost each time round: as decay says, and above highFrequency as its ratio says
				const double lost = -60.0 * (m_comb[i].delay + m_allPass[0][i].delay + m_allPass[1][i].delay) / ((double)p.decay * sampleRate);
				const double lostHigh = lost / p.highRatio;
				const double k = std::pow(10.0, (lostHigh - lost) / 40.0), g = std::pow(10.0, (lostHigh + lost) / 40.0) * 0.7071;
				m_b0[i] = (float)(g * (k * t + 1.0) / (t + k));
				m_b1[i] = (float)(g * (1.0 - k * t) / (t + k));
				m_a[i] = (float)((t - k) / (t + k));
			}
			m_wet = p.wet;
			m_dry = p.dry;
		}

		void Process(float* memory, const Block& block)
		{
			// out: 0 to 3 the corners, 4 the center
			static constexpr uint8_t TWO[TAPS] = {0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1};
			static constexpr uint8_t FOUR[TAPS] = {0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 0, 0, 0, 0, 3, 3, 3};
			const int channels = (int)m_mode;
			for (int i = 0; i < block.samples; i++)
			{
				float in = 0.0f;
				for (int c = 0; c < channels; c++)
					in += (float)block.channel[c][i];
				m_inState = Quiet(m_inA * m_inState + (1.0f - m_inA) * in);
				float early[5] = {};
				for (int t = 0; t < TAPS; t++)
				{
					const int to = m_mode == Reverb2Mode::Two ? TWO[t] : m_mode == Reverb2Mode::Six && t == 0 ? 4 : FOUR[t];
					early[to] += m_line.Back(memory, m_tap[t] + 1) * m_gain[t];
				}
				const float pre = m_line.Back(memory, m_lateTap + 1) * m_lateLevel;
				m_line.Write(memory, m_inState);
				float s[4], o[4], wet[MAX_CHANNELS];
				for (int c = 0; c < 4; c++)
				{
					const float x = m_comb[c].Out(memory);
					s[c] = x * m_b0[c] + m_state[c];
					m_state[c] = Quiet(x * m_b1[c] + s[c] * m_a[c]);
				}
				const float feed[4] = {pre + s[1] + s[2], pre - (s[0] + s[3]), pre + s[0] - s[3], pre + s[1] - s[2]};
				for (int c = 0; c < 4; c++)
				{
					o[c] = m_allPass[1][c].AllPass(memory, m_allPass[0][c].AllPass(memory, feed[c], m_coef[0]), m_coef[1]);
					m_comb[c].Write(memory, o[c]);
				}
				for (int c = 0; c < (m_mode == Reverb2Mode::Two ? 2 : 4); c++)
					wet[c] = early[c] + o[c];
				if (m_mode == Reverb2Mode::Six)
				{
					wet[4] = early[4] + m_center.Tick(memory, 0.5f * (o[2] - o[3]));
					wet[5] = early[0] + early[1] + early[2] + early[3] + early[4] + o[3];
				}
				for (int c = 0; c < channels; c++)
					block.channel[c][i] = ToSample((float)block.channel[c][i] * m_dry + wet[c] * m_wet);
			}
		}

	  private:
		static constexpr int TAPS = 20;

		static float Level(int32_t hundredths)
		{
			return std::pow(10.0f, (float)std::min(hundredths, 5000) / 2000.0f);
		}

		Line m_line, m_center, m_comb[4], m_allPass[2][4];
		uint32_t m_tap[TAPS], m_lateTap, m_length;
		float m_gain[TAPS], m_lateLevel, m_inA, m_inState, m_coef[2], m_wet, m_dry;
		float m_b0[4], m_b1[4], m_a[4], m_state[4];
		Reverb2Mode m_mode;
	};
} // namespace axfx
