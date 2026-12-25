#pragma once
// The delay and the two reverbs of snd_user and snduser2 (AXFXDelay*, AXFXReverbHi*, AXFXReverbStd*).
//
// Own code after the usual design (Schroeder/Moorer: a pre-delay, combs side by side, all-passes one after the other, a one-pole
// low-pass). The delay lengths, gains and limits are what the console's library was measured to do with clicks and noise; the delays
// give the same samples, the reverbs differ by 1 at most. No Cemu headers here, so that ps5/tests/axfx builds on its own.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace axfx
{
	constexpr int CHANNELS = 3; // left, right, surround
	constexpr int MAX_CHANNELS = 6;

	// one block, host byte order. An effect uses as many of the channels as it has
	struct Block
	{
		int32_t* channel[MAX_CHANNELS];
		int samples;
	};

	// A tail that fades for half a minute ends in numbers so small that the processor takes many times longer for each (measured on a
	// PC: 4 us a block, then 230). A sample is a whole number, so that far below 1 is silence
	inline float Quiet(float v)
	{
		return std::fabs(v) < 1e-12f ? 0.0f : v; // by size, not by sign: the sign of sound can't be predicted
	}

	inline int32_t ToSample(float v)
	{
		return v >= 2147483520.0f ? 2147483520 : v <= -2147483648.0f ? INT32_MIN : (int32_t)v;
	}

	enum class Status : uint32_t
	{
		Off,
		New, // the next callback only empties the lines
		On,
	};

	struct ReverbParams
	{
		uint32_t earlyMode;
		float preDelayMax;
		float preDelay;
		uint32_t lateMode;
		float lateTime;
		float coloration;
		float damping;
		float crosstalk; // ReverbHi
		float earlyGain;
		float lateGain;
		float outGain;
		float sendGain;
	};

	// HI: three combs, three taps for the early reflections, an all-pass more, crosstalk
	// N: 3 channels, or 4 for Dolby Pro Logic II (left, right, left surround, right surround)
	template<bool HI, int N = CHANNELS>
	class Reverb
	{
	  public:
		static constexpr int COMBS = HI ? 3 : 2;
		static constexpr uint32_t EARLY_MAX = HI ? 3889 : 1283;

		static bool AreValid(const ReverbParams& p)
		{
			const auto share = [](float v) { return v >= 0.0f && v <= 1.0f; };
			return p.earlyMode < 8 && p.lateMode < 6 && p.preDelayMax >= 0.0f && p.preDelay >= 0.0f && p.preDelay <= p.preDelayMax && p.lateTime >= 0.0f &&
				   share(p.coloration) && share(p.damping) && (!HI || share(p.crosstalk)) && share(p.earlyGain) && share(p.lateGain) && share(p.outGain) &&
				   share(p.sendGain);
		}

		static uint32_t MemSize(float preDelayMax, uint32_t sampleRate)
		{
			uint32_t words = N * (EARLY_MAX + ALL_PASS_MAX[0] + ALL_PASS_MAX[1] + PreDelayLength(preDelayMax, sampleRate));
			for (int i = 0; i < COMBS; i++)
				words += N * COMB_MAX[i];
			for (int c = 0; HI && c < N; c++)
				words += LAST_ALL_PASS[c];
			return words * sizeof(float);
		}

		// AreValid(p) holds, and the lines get MemSize bytes at each Process
		void Init(const ReverbParams& p, uint32_t sampleRate)
		{
			m_preDelayMax = PreDelayLength(p.preDelayMax, sampleRate);
			m_preDelay = std::min(PreDelayLength(p.preDelay, sampleRate), m_preDelayMax);
			m_earlyMode = (uint8_t)p.earlyMode;
			m_lateMode = (uint8_t)p.lateMode;
			for (int i = 0; i < COMBS; i++) // -60 dB after lateTime
				m_combGain[i] = p.lateTime > 0.0f ? std::pow(10.0f, -3.0f * (float)COMB[m_lateMode][i] / (p.lateTime * (float)sampleRate)) : 0.0f;
			m_coloration = p.coloration;
			m_damping = std::min(1.0f - p.damping, 0.95f);
			m_crosstalk = p.crosstalk * (N == 3 ? 0.5f : 0.333333f);
			m_earlyGain = p.earlyGain;
			m_lateGain = p.lateGain * 0.6f;
			m_outGain = p.outGain;
			m_sendGain = p.sendGain;
			m_status = Status::New;
		}

		void Stop()
		{
			m_status = Status::Off;
		}

		// in and out are the same block. busIn (may be null) is added to the input, busOut (may be null) gets a copy at the send gain
		void Process(float* lines, const Block& block, const Block* busIn, const Block* busOut)
		{
			if (m_status == Status::Off)
				return;
			if (m_status == Status::New)
			{
				std::memset(lines, 0, WordCount() * sizeof(float));
				std::memset(m_lowPass, 0, sizeof(m_lowPass));
				m_earlyPos = m_prePos = 0;
				std::memset(m_combPos, 0, sizeof(m_combPos));
				std::memset(m_allPassPos, 0, sizeof(m_allPassPos));
				std::memset(m_lastPos, 0, sizeof(m_lastPos));
				m_status = Status::On;
			}
			const uint16_t* comb = COMB[m_lateMode];
			const uint16_t* allPass = ALL_PASS[m_lateMode];
			for (int i = 0; i < block.samples; i++)
			{
				float early[N], late[N];
				float* line = lines;
				for (int c = 0; c < N; c++)
				{
					float in = (float)block.channel[c][i];
					if (busIn)
						in += (float)busIn->channel[c][i];

					early[c] = Early(line, in);
					line += EARLY_MAX;

					float x = in;
					if (m_preDelay)
					{
						x = line[m_prePos];
						line[m_prePos] = in;
					}
					line += m_preDelayMax;

					float sum = 0.0f;
					for (int k = 0; k < COMBS; k++)
					{
						float& z = line[m_combPos[k]];
						sum += z;
						z = Quiet(x + z * m_combGain[k]);
						line += COMB_MAX[k];
					}
					for (int k = 0; k < 2; k++)
					{
						sum = AllPass(line[m_allPassPos[k]], sum);
						line += ALL_PASS_MAX[k];
					}
					if constexpr (HI)
					{
						sum = AllPass(line[m_lastPos[c]], sum);
						line += LAST_ALL_PASS[c];
					}
					m_lowPass[c] = Quiet(sum * (1.0f - m_damping) + m_lowPass[c] * m_damping);
					late[c] = m_lowPass[c];
				}
				Step(m_earlyPos, EARLY_MAX);
				if (m_preDelay)
					Step(m_prePos, m_preDelay);
				for (int k = 0; k < COMBS; k++)
					Step(m_combPos[k], comb[k]);
				for (int k = 0; k < 2; k++)
					Step(m_allPassPos[k], allPass[k]);
				for (int c = 0; HI && c < N; c++)
					Step(m_lastPos[c], LAST_ALL_PASS[c]);

				float wet[N];
				for (int c = 0; c < N; c++)
					wet[c] = early[c] * m_earlyGain + late[c] * m_lateGain;
				float all = wet[0];
				for (int c = 1; c < N; c++)
					all += wet[c];
				for (int c = 0; c < N; c++)
				{
					const float out = HI ? wet[c] + (all - wet[c]) * m_crosstalk : wet[c];
					block.channel[c][i] = ToSample(out * m_outGain);
					if (busOut)
						busOut->channel[c][i] = ToSample(out * m_sendGain);
				}
			}
		}

	  private:
		static constexpr uint16_t COMB[6][3] = {{1789, 1999, 2333}, {149, 293, 449}, {947, 1361, 1531}, {1279, 1531, 1973}, {1531, 1847, 2297}, {1823, 2357, 2693}};
		static constexpr uint16_t COMB_MAX[3] = {1823, 2357, 2693};
		static constexpr uint16_t ALL_PASS[6][2] = {{433, 149}, {251, 103}, {433, 137}, {509, 149}, {563, 179}, {571, 137}};
		static constexpr uint16_t ALL_PASS_MAX[2] = {571, 179};
		static constexpr uint16_t LAST_ALL_PASS[4] = {47, 73, 67, 71};
		// ReverbHi: three taps. ReverbStd: one, that feeds back
		static constexpr uint16_t EARLY_TAP[8][3] = {{157, 479, 829}, {317, 809, 1117}, {479, 941, 1487}, {641, 1259, 1949}, {797, 1667, 2579}, {967, 1901, 2903}, {1123, 2179, 3413}, {1279, 2477, 3889}};
		static constexpr float EARLY_GAIN[8][3] = {{0.24f, -0.6f, 0.18f}, {0.3f, -0.57f, 0.18f}, {0.36f, -0.54f, 0.18f}, {0.45f, -0.51f, 0.18f}, {-0.54f, 0.48f, 0.18f}, {-0.6f, 0.42f, 0.18f}, {-0.6f, 0.42f, 0.18f}, {-0.6f, 0.42f, 0.18f}};
		static constexpr uint16_t EARLY_COMB[8] = {163, 317, 479, 641, 797, 967, 1123, 1283};

		static uint32_t PreDelayLength(float seconds, uint32_t sampleRate)
		{
			return (uint32_t)(seconds * (float)sampleRate);
		}

		uint32_t WordCount() const
		{
			uint32_t words = N * (EARLY_MAX + ALL_PASS_MAX[0] + ALL_PASS_MAX[1] + m_preDelayMax);
			for (int i = 0; i < COMBS; i++)
				words += N * COMB_MAX[i];
			for (int c = 0; HI && c < N; c++)
				words += LAST_ALL_PASS[c];
			return words;
		}

		static void Step(uint16_t& pos, uint32_t length)
		{
			pos = pos + 1u >= length ? 0 : pos + 1;
		}

		static void Step(uint32_t& pos, uint32_t length)
		{
			pos = pos + 1 >= length ? 0 : pos + 1;
		}

		float Early(float* line, float in) const
		{
			const auto at = [&](uint32_t delay) -> float { return line[m_earlyPos >= delay ? m_earlyPos - delay : m_earlyPos + EARLY_MAX - delay]; };
			if constexpr (HI)
			{
				const uint16_t* tap = EARLY_TAP[m_earlyMode];
				const float* gain = EARLY_GAIN[m_earlyMode];
				const float out = at(tap[0]) * gain[0] + at(tap[1]) * gain[1] + at(tap[2]) * gain[2];
				line[m_earlyPos] = in;
				return out;
			}
			else
			{
				const float z = at(EARLY_COMB[m_earlyMode]);
				line[m_earlyPos] = Quiet(in + z * (m_earlyMode < 4 ? -0.33f : 0.33f));
				return z * 0.6f;
			}
		}

		float AllPass(float& z, float in) const
		{
			const float kept = Quiet(in + z * m_coloration);
			const float out = z - kept * m_coloration;
			z = kept;
			return out;
		}

		float m_combGain[COMBS];
		float m_coloration, m_damping, m_crosstalk, m_earlyGain, m_lateGain, m_outGain, m_sendGain;
		float m_lowPass[N];
		uint32_t m_preDelayMax, m_preDelay, m_prePos;
		uint16_t m_earlyPos, m_combPos[COMBS], m_allPassPos[2], m_lastPos[N];
		uint8_t m_earlyMode, m_lateMode;
		Status m_status;
	};

	// a delay line of its own for each channel, in whole numbers with gains of 1/128
	// EQUAL: all channels have the same length and gains, which are kept once
	template<int N, bool EQUAL = false>
	class DelayLines
	{
	  public:
		static constexpr int OWN = EQUAL ? 1 : N;

		void Init(const uint32_t (&length)[OWN], const int32_t (&feedback)[OWN], const int32_t (&outGain)[OWN], int32_t lowPass, int32_t sendGain)
		{
			for (int c = 0; c < OWN; c++)
			{
				m_length[c] = length[c];
				m_feedback[c] = (uint8_t)feedback[c];
				m_outGain[c] = (uint8_t)outGain[c];
			}
			m_lowPassGain = (uint8_t)lowPass;
			m_sendGain = (uint8_t)sendGain;
			m_status = Status::New;
		}

		void Stop()
		{
			m_status = Status::Off;
		}

		// lines: the channels' lines, one after the other, stride apart (0: each its own length)
		void Process(int32_t* lines, uint32_t stride, const Block& block, const Block* busIn, const Block* busOut)
		{
			if (m_status == Status::Off)
				return;
			if (m_status == Status::New)
			{
				uint32_t words = stride * N;
				for (int c = 0; !stride && c < N; c++)
					words += m_length[EQUAL ? 0 : c];
				std::memset(lines, 0, words * sizeof(int32_t));
				std::memset(m_pos, 0, sizeof(m_pos));
				std::memset(m_history, 0, sizeof(m_history));
				m_status = Status::On;
				return; // the first block stays as it is
			}
			for (int c = 0; c < N; c++)
			{
				const int own = EQUAL ? 0 : c;
				const uint32_t length = m_length[own];
				uint32_t pos = m_pos[own];
				int32_t history = m_history[c];
				for (int i = 0; i < block.samples; i++)
				{
					int64_t in = block.channel[c][i];
					if (busIn)
						in += busIn->channel[c][i];
					history = (int32_t)((in * (128 - m_lowPassGain) + (int64_t)history * m_lowPassGain) >> 7);
					const int64_t z = lines[pos];
					lines[pos] = (int32_t)(history + ((z * m_feedback[own]) >> 7));
					block.channel[c][i] = (int32_t)((z * m_outGain[own]) >> 7);
					if (busOut)
						busOut->channel[c][i] = (int32_t)((z * m_sendGain) >> 7);
					pos = pos + 1 >= length ? 0 : pos + 1;
				}
				if (!EQUAL || c == N - 1)
					m_pos[own] = pos;
				m_history[c] = history;
				lines += stride ? stride : length;
			}
		}

	  private:
		uint32_t m_length[OWN], m_pos[OWN];
		int32_t m_history[N];
		uint8_t m_feedback[OWN], m_outGain[OWN], m_lowPassGain, m_sendGain;
		Status m_status;
	};
	using Delay = DelayLines<CHANNELS>;
} // namespace axfx
