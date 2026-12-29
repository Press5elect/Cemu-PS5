// Cemu-PS5: snd_user's and snduser2's further effects (AXFX): chorus, delays, reverbs and the others, for two to six channels. Own code.
//
// This file has what a game sees: its structures (settings, and room for the state of the effect), the memory and the calls. The sound
// itself is in the headers.
//
// Copyright (C) 2026 Press5elect
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/snd_user/AXFX2Effects.h"
#include "Cafe/OS/libs/snd_user/AXFXChorus.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/OS/libs/coreinit/coreinit_MEM.h"
#include "Cafe/OS/libs/coreinit/coreinit_Misc.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/SaveState/StateStream.h"

namespace snd_user
{
	// snd_user.cpp: the allocator of AXFXSetHooks
	extern MEMPTR<void> s_fxAlloc, s_fxFree;
	void* AXFXInternalAlloc(uint32 size, bool clearToZero);
	void AXFXInternalFree(void* mem);
} // namespace snd_user

namespace ps5effects
{
	constexpr sint32 MAX_SAMPLES = 144; // 3 ms at 48 kHz

	uint32 SampleRate()
	{
		return (uint32)snd_core::AXGetInputSamplesPerSec();
	}

	void Deprecated(const char* name)
	{
		cemuLog_logDebug(LogType::SoundAPI, "{}: the game uses the deprecated name", name);
	}

	void OutOfRange(const char* name)
	{
		cemuLog_log(LogType::APIErrors, "{}: a setting is out of range", name);
	}

	/* memory. snd_user has a second pair of functions (AXFX2SetMemAllocFns) for the newer effects, snduser2 one pair for all */

	MEMPTR<void> s_alloc2, s_free2;

	void DefaultAlloc(PPCInterpreter_t* hCPU)
	{
		const MEMPTR<void> memory = coreinit::_weak_MEMAllocFromDefaultHeap(hCPU->gpr[3]);
		osLib_returnFromFunction(hCPU, memory.GetMPTR());
	}

	void DefaultFree(PPCInterpreter_t* hCPU)
	{
		const MEMPTR<void> memory{hCPU->gpr[3]};
		coreinit::_weak_MEMFreeToDefaultHeap(memory.GetPtr());
		osLib_returnFromFunction(hCPU, 0);
	}

	template<bool SND2>
	void DefaultHooks()
	{
		MEMPTR<void>&alloc = SND2 ? snd_user::s_fxAlloc : s_alloc2, &free = SND2 ? snd_user::s_fxFree : s_free2;
		if (alloc)
			return;
		alloc = RPLLoader_MakePPCCallable(DefaultAlloc);
		free = RPLLoader_MakePPCCallable(DefaultFree);
	}

	template<bool SND2>
	void* Alloc(uint32 size)
	{
		DefaultHooks<SND2>();
		const MEMPTR<void> memory{PPCCoreCallback(SND2 ? snd_user::s_fxAlloc : s_alloc2, size)};
		return memory.GetPtr();
	}

	template<bool SND2>
	void Free(void* memory)
	{
		DefaultHooks<SND2>();
		if (memory)
			PPCCoreCallback(SND2 ? snd_user::s_fxFree : s_free2, memory);
	}

	template<bool SND2>
	uint32 SetMemAllocFns(void* allocFunc, void* freeFunc)
	{
		if (!allocFunc || !freeFunc)
			return 0;
		(SND2 ? snd_user::s_fxAlloc : s_alloc2) = allocFunc;
		(SND2 ? snd_user::s_fxFree : s_free2) = freeFunc;
		return 1;
	}

	template<bool SND2>
	uint32 GetMemAllocFns(MEMPTR<void>* allocFunc, MEMPTR<void>* freeFunc)
	{
		if (!allocFunc || !freeFunc)
			return 0;
		DefaultHooks<SND2>();
		*allocFunc = SND2 ? snd_user::s_fxAlloc : s_alloc2;
		*freeFunc = SND2 ? snd_user::s_fxFree : s_free2;
		return 1;
	}

	// The start of a game's structure: the effect's lines and its state
	template<size_t ROOM>
	struct Room
	{
		template<typename T>
		T& Get()
		{
			static_assert(sizeof(T) <= ROOM - 8 && alignof(T) <= 4 && std::is_trivially_copyable_v<T>);
			return *reinterpret_cast<T*>(state);
		}

		void Forget() // a structure from the stack holds anything
		{
			lines = nullptr;
			linesSize = 0;
		}

		// from the allocator of AXFXSetHooks. The lines stay when they are large enough
		bool Reserve(uint32 size)
		{
			if (size == 0)
				return false;
			if (lines && linesSize >= size)
				return true;
			Release();
			lines = snd_user::AXFXInternalAlloc(size, false);
			linesSize = lines ? size : 0;
			return lines != nullptr;
		}

		void Release()
		{
			if (lines)
				snd_user::AXFXInternalFree(lines.GetPtr());
			Forget();
		}

		// from the newer one
		template<bool SND2>
		bool Reserve2(uint32 size)
		{
			lines = Alloc<SND2>(size);
			linesSize = lines ? size : 0;
			return lines != nullptr;
		}

		template<bool SND2>
		void Release2()
		{
			if (lines)
				Free<SND2>(lines.GetPtr());
			Forget();
		}

		float* Lines()
		{
			return (float*)lines.GetPtr();
		}

		MEMPTR<void> lines;
		uint32be linesSize;
		uint8 state[ROOM - 8];
	};

	/* a block, in host byte order */

	struct AuxSamples
	{
		MEMPTR<sint32be> channel[axfx::MAX_CHANNELS];
	};

	struct HostBlock : axfx::Block
	{
		// aux: a pointer for each of the channels
		HostBlock(const MEMPTR<sint32be>* aux, sint32 channels, sint32 count)
			: m_aux(aux), m_channels(channels)
		{
			samples = std::clamp<sint32>(count, 0, MAX_SAMPLES);
			for (sint32 c = 0; c < axfx::MAX_CHANNELS; c++)
				channel[c] = m_data[c];
			for (sint32 c = 0; c < channels; c++)
			{
				const sint32be* from = aux[c].GetPtr();
				for (sint32 i = 0; i < samples; i++)
					m_data[c][i] = from ? (sint32)from[i] : 0;
			}
		}

		~HostBlock()
		{
			for (sint32 c = 0; c < m_channels; c++)
			{
				sint32be* to = m_aux[c].GetPtr();
				for (sint32 i = 0; to && i < samples; i++)
					to[i] = m_data[c][i];
			}
		}

	  private:
		const MEMPTR<sint32be>* m_aux;
		sint32 m_channels;
		sint32 m_data[axfx::MAX_CHANNELS][MAX_SAMPLES];
	};

	template<int N>
	struct Bus
	{
		MEMPTR<sint32be> channel[N];
	};

	template<int N, typename TRun>
	void WithBuses(const MEMPTR<sint32be>* aux, const Bus<N>* busIn, const Bus<N>* busOut, TRun run, sint32 samples = snd_core::AXGetInputSamplesPerFrame())
	{
		HostBlock block(aux, N, samples);
		std::optional<HostBlock> in, out;
		if (busIn)
			in.emplace(busIn->channel, N, samples);
		if (busOut)
			out.emplace(busOut->channel, N, samples);
		run(block, busIn ? &*in : nullptr, busOut ? &*out : nullptr);
	}

	/* AXFXChorus, AXFXChorusExp, and both for Dolby Pro Logic II (four channels) */

	template<int N>
	struct ChorusExpData
	{
		using Effect = axfx::Chorus<N>;
		Room<N == 3 ? 128 : 148> room;
		float32be delay; // milliseconds
		float32be depth;
		float32be rate;
		float32be feedback;
		MEMPTR<Bus<N>> busIn;
		MEMPTR<Bus<N>> busOut;
		float32be outGain;
		float32be sendGain;

		static uint32 GetMemSize(ChorusExpData*)
		{
			return Effect::MemSize(SampleRate() / 10);
		}

		static uint32 Setup(ChorusExpData* d, bool skip)
		{
			Effect& effect = d->room.template Get<Effect>();
			const axfx::ChorusParams params{d->delay, d->depth, d->rate, d->feedback, d->outGain, d->sendGain};
			effect.Stop();
			if (!Effect::AreValid(params) || !d->room.Reserve(GetMemSize(d)))
			{
				OutOfRange("AXFXChorus");
				Shutdown(d);
				return 0;
			}
			// 32000: at 48 kHz the library's wave is faster too, and with four channels its delay is shorter
			effect.Reset(d->room.Lines(), SampleRate() / 10, params, N == 4 ? 32000 : SampleRate(), SampleRate(), 32000, skip);
			return 1;
		}

		static uint32 Init(ChorusExpData* d)
		{
			d->room.Forget();
			return Setup(d, false);
		}

		static uint32 Settings(ChorusExpData* d) { return Setup(d, true); }
		static uint32 SettingsUpdate(ChorusExpData* d) { return Setup(d, true); }

		static void Shutdown(ChorusExpData* d)
		{
			d->room.template Get<Effect>().Stop();
			d->room.Release();
		}

		static void Callback(AuxSamples* aux, ChorusExpData* d)
		{
			WithBuses<N>(aux->channel, d->busIn.GetPtr(), d->busOut.GetPtr(), [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
				if (d->room.lines)
					d->room.template Get<Effect>().Process(d->room.Lines(), block, in, out);
			});
		}
	};
	static_assert(offsetof(ChorusExpData<3>, sendGain) == 156 && offsetof(ChorusExpData<4>, sendGain) == 176);

	template<int N>
	struct ChorusData : ChorusExpData<N>
	{
		using Exp = ChorusExpData<N>;
		uint32be simpleDelay;	 // milliseconds
		uint32be simpleDepth;	 // milliseconds
		uint32be simplePeriod; // milliseconds

		void ApplySimple()
		{
			const float ms = (float)(uint32)simpleDelay;
			this->delay = ms;
			this->depth = (float)(uint32)simpleDepth / ms; // nothing divided by nothing isn't valid either
			this->rate = 1000.0f / (float)(uint32)simplePeriod;
			this->feedback = 0.0f;
			this->busIn = nullptr;
			this->busOut = nullptr;
			this->outGain = 1.0f;
			this->sendGain = 0.0f;
		}

		static uint32 GetMemSize(ChorusData* d) { return Exp::GetMemSize(d); }
		static uint32 Init(ChorusData* d)
		{
			d->ApplySimple();
			return Exp::Init(d);
		}
		static uint32 Settings(ChorusData* d)
		{
			d->ApplySimple();
			return Exp::Settings(d);
		}
		static void Shutdown(ChorusData* d) { Exp::Shutdown(d); }
		static void Callback(AuxSamples* aux, ChorusData* d) { Exp::Callback(aux, d); }
	};
	static_assert(sizeof(ChorusData<3>) == 172 && sizeof(ChorusData<4>) == 192);

	/* the delays and reverbs for Dolby Pro Logic II. The library wants a sound mode for it (AXGetMode); here they always work */

	struct DelayDpl2Data
	{
		using Effect = axfx::DelayLines<4>;
		Room<84> room;
		uint32be delay[4];	  // milliseconds
		uint32be feedback[4]; // percent
		uint32be outGain[4];  // percent

		static uint32 GetMemSize(DelayDpl2Data* d)
		{
			return ((uint32)d->delay[0] + (uint32)d->delay[1] + (uint32)d->delay[2] + (uint32)d->delay[3]) * (SampleRate() / 1000) * sizeof(sint32);
		}

		static uint32 Settings(DelayDpl2Data* d)
		{
			Effect& effect = d->room.Get<Effect>();
			effect.Stop();
			uint32 length[4];
			sint32 feedback[4], outGain[4];
			for (sint32 c = 0; c < 4; c++)
			{
				if (d->delay[c] == 0 || d->feedback[c] >= 100 || d->outGain[c] > 100)
				{
					OutOfRange("AXFXDelayDpl2");
					Shutdown(d);
					return 0;
				}
				length[c] = d->delay[c] * (SampleRate() / 1000);
				feedback[c] = d->feedback[c] * 128 / 100;
				outGain[c] = d->outGain[c] * 128 / 100;
			}
			if (!d->room.Reserve(GetMemSize(d)))
				return 0;
			effect.Init(length, feedback, outGain, 0, 0);
			return 1;
		}

		static uint32 Init(DelayDpl2Data* d)
		{
			d->room.Forget();
			return Settings(d);
		}

		static void Shutdown(DelayDpl2Data* d)
		{
			d->room.Get<Effect>().Stop();
			d->room.Release();
		}

		static void Callback(AuxSamples* aux, DelayDpl2Data* d)
		{
			WithBuses<4>(aux->channel, nullptr, nullptr, [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
				if (d->room.lines)
					d->room.Get<Effect>().Process((sint32*)d->room.lines.GetPtr(), 0, block, in, out);
			});
		}
	};
	static_assert(sizeof(DelayDpl2Data) == 132);

	struct DelayExpDpl2Data
	{
		using Effect = axfx::DelayLines<4, true>;
		Room<64> room;
		float32be delayMax; // milliseconds
		float32be delay;
		float32be feedback;
		float32be lowPass;
		MEMPTR<Bus<4>> busIn;
		MEMPTR<Bus<4>> busOut;
		float32be outGain;
		float32be sendGain;

		static uint32 Samples(float ms)
		{
			return (uint32)(ms * (float)(SampleRate() / 1000));
		}

		static uint32 GetMemSize(DelayExpDpl2Data* d)
		{
			return Samples(std::max((float)d->delayMax, 0.0f)) * sizeof(sint32) * 4;
		}

		static uint32 Settings(DelayExpDpl2Data* d)
		{
			Effect& effect = d->room.Get<Effect>();
			effect.Stop();
			const float feedback = d->feedback;
			if (!((float)d->delayMax > 0.0f) || !axfx::InRange(d->delay, 0.0f, d->delayMax) || !(feedback >= 0.0f && feedback < 1.0f) || !axfx::InRange(d->lowPass, 0.0f, 1.0f) ||
				!axfx::InRange(d->outGain, 0.0f, 1.0f) || !axfx::InRange(d->sendGain, 0.0f, 1.0f) || !d->room.Reserve(GetMemSize(d)))
			{
				OutOfRange("AXFXDelayExpDpl2");
				Shutdown(d);
				return 0;
			}
			effect.Init({std::max<uint32>(Samples(d->delay), 1)}, {(sint32)(feedback * 128.0f)}, {(sint32)((float)d->outGain * 128.0f)}, (sint32)(std::min(1.0f - (float)d->lowPass, 0.95f) * 128.0f),
						(sint32)((float)d->sendGain * 128.0f));
			return 1;
		}

		static uint32 SettingsUpdate(DelayExpDpl2Data* d) { return Settings(d); }

		static uint32 Init(DelayExpDpl2Data* d)
		{
			d->room.Forget();
			return Settings(d);
		}

		static void Shutdown(DelayExpDpl2Data* d)
		{
			d->room.Get<Effect>().Stop();
			d->room.Release();
		}

		static void Callback(AuxSamples* aux, DelayExpDpl2Data* d)
		{
			WithBuses<4>(aux->channel, d->busIn.GetPtr(), d->busOut.GetPtr(), [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
				if (d->room.lines)
					d->room.Get<Effect>().Process((sint32*)d->room.lines.GetPtr(), Samples(d->delayMax), block, in, out);
			});
		}
	};
	static_assert(sizeof(DelayExpDpl2Data) == 96);

	struct CrosstalkField
	{
		float32be crosstalk;
		float Get() const { return crosstalk; }
		void Set(float v) { crosstalk = v; }
	};

	template<int WHICH> // two of the same type can't share an address
	struct NoCrosstalk
	{
		float Get() const { return 0.0f; }
		void Set(float) {}
	};

	template<bool HI>
	struct ReverbExpDpl2Data
	{
		using Effect = axfx::Reverb<HI, 4>;
		Room<HI ? 320 : 208> room;
		uint32be earlyMode;
		float32be preDelayMax; // seconds
		float32be preDelay;
		uint32be lateMode;
		float32be lateTime;
		float32be coloration;
		float32be damping;
		[[no_unique_address]] std::conditional_t<HI, CrosstalkField, NoCrosstalk<0>> crosstalk;
		float32be earlyGain;
		float32be lateGain;
		MEMPTR<Bus<4>> busIn;
		MEMPTR<Bus<4>> busOut;
		float32be outGain;
		float32be sendGain;

		static uint32 GetMemSize(ReverbExpDpl2Data* d)
		{
			return Effect::MemSize(d->preDelayMax, SampleRate());
		}

		static uint32 Settings(ReverbExpDpl2Data* d)
		{
			Effect& effect = d->room.template Get<Effect>();
			effect.Stop();
			const axfx::ReverbParams params{d->earlyMode, d->preDelayMax, d->preDelay, d->lateMode, d->lateTime, d->coloration, d->damping, d->crosstalk.Get(), d->earlyGain, d->lateGain, d->outGain, d->sendGain};
			if (!Effect::AreValid(params) || !d->room.Reserve(GetMemSize(d)))
			{
				OutOfRange("AXFXReverbDpl2");
				Shutdown(d);
				return 0;
			}
			effect.Init(params, SampleRate());
			return 1;
		}

		static uint32 SettingsUpdate(ReverbExpDpl2Data* d) { return Settings(d); }

		static uint32 Init(ReverbExpDpl2Data* d)
		{
			d->room.Forget();
			return Settings(d);
		}

		static void Shutdown(ReverbExpDpl2Data* d)
		{
			d->room.template Get<Effect>().Stop();
			d->room.Release();
		}

		static void Callback(AuxSamples* aux, ReverbExpDpl2Data* d)
		{
			WithBuses<4>(aux->channel, d->busIn.GetPtr(), d->busOut.GetPtr(), [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
				if (d->room.lines)
					d->room.template Get<Effect>().Process(d->room.Lines(), block, in, out);
			});
		}
	};
	static_assert(offsetof(ReverbExpDpl2Data<true>, sendGain) == 372 && offsetof(ReverbExpDpl2Data<false>, sendGain) == 256);

	template<bool HI>
	struct ReverbDpl2Data : ReverbExpDpl2Data<HI>
	{
		using Exp = ReverbExpDpl2Data<HI>;
		float32be simpleColoration;
		float32be mix;
		float32be time;
		float32be simpleDamping;
		float32be simplePreDelay;
		[[no_unique_address]] std::conditional_t<HI, CrosstalkField, NoCrosstalk<1>> simpleCrosstalk;

		void ApplySimple()
		{
			this->earlyMode = 5;
			this->preDelayMax = simplePreDelay;
			this->preDelay = simplePreDelay;
			this->lateMode = 0;
			this->lateTime = time;
			this->coloration = simpleColoration;
			this->damping = simpleDamping;
			this->crosstalk.Set(simpleCrosstalk.Get());
			this->earlyGain = 0.0f;
			this->lateGain = 1.0f;
			this->busIn = nullptr;
			this->busOut = nullptr;
			this->outGain = mix;
			this->sendGain = 0.0f;
		}

		static uint32 GetMemSize(ReverbDpl2Data* d)
		{
			return Exp::Effect::MemSize(d->simplePreDelay, SampleRate());
		}
		static uint32 Init(ReverbDpl2Data* d)
		{
			d->ApplySimple();
			return Exp::Init(d);
		}
		static uint32 Settings(ReverbDpl2Data* d)
		{
			d->ApplySimple();
			return Exp::Settings(d);
		}
		static void Shutdown(ReverbDpl2Data* d) { Exp::Shutdown(d); }
		static void Callback(AuxSamples* aux, ReverbDpl2Data* d) { Exp::Callback(aux, d); }
	};
	static_assert(sizeof(ReverbDpl2Data<true>) == 400 && sizeof(ReverbDpl2Data<false>) == 280);

	/* AXFXMultiCh*. rate: 2 = 48 kHz, others 32 kHz */

	uint32 RateOf(uint32 rate)
	{
		return rate == 2 ? 48000 : 32000;
	}

	// from the third argument of a callback, which an old game may not pass
	sint32 SamplesOf(const snd_core::AXAUXCBCHANNELINFO* info)
	{
		const sint32 usual = snd_core::AXGetInputSamplesPerFrame();
		return info ? std::min<sint32>((uint32)info->numSamples, MAX_SAMPLES) : usual;
	}

	template<bool SND2>
	struct MultiChChorusData
	{
		static constexpr uint32 OLDER_LENGTH = 3200; // of the older engine's lines, at any rate

		uint32be mode; // 1, 2, 3: older engine with 2, 4, 6 channels; 4, 5, 6: newer one
		uint32be sampleRate;
		Room<184> room;
		uint32be flags;
		float32be delay; // milliseconds
		float32be depth;
		float32be rate;
		float32be feedback;
		MEMPTR<Bus<6>> busIn;
		MEMPTR<Bus<6>> busOut;
		float32be outGain;
		float32be sendGain;

		struct Newer
		{
			static constexpr uint32 MAGIC = 0x41584348;
			uint32 magic;
			uint32 self; // a copy of the structure isn't the effect
			uint32 mode;
			uint32 sampleRate;
			uint32 skip;
			axfx::WideChorus effect;
		};

		static int ChannelsOf(uint32 mode)
		{
			return (int)(mode - 3) * 2;
		}

		Newer* GetNewer()
		{
			Newer& newer = room.template Get<Newer>();
			return newer.magic == Newer::MAGIC && newer.self == MEMPTR<void>(this).GetMPTR() ? &newer : nullptr;
		}

		static uint32 NewerMemSize(uint32 mode, uint32 sampleRate)
		{
			return axfx::WideChorus::MemSize(ChannelsOf(mode), sampleRate) + 148;
		}

		// runs f with the older engine of the mode
		template<typename F>
		static auto Older(MultiChChorusData* d, F f)
		{
			switch ((uint32)d->mode)
			{
			case 1: return f(d->room.template Get<axfx::Chorus<2>>());
			case 2: return f(d->room.template Get<axfx::Chorus<4>>());
			default: return f(d->room.template Get<axfx::Chorus<6>>());
			}
		}

		static uint32 GetMemSize(MultiChChorusData* d)
		{
			const uint32 mode = d->mode;
			if (mode < 1 || mode > 6)
				return (uint32)-1;
			if (mode <= 3)
				return mode * axfx::Chorus<2>::MemSize(OLDER_LENGTH);
			const Newer* newer = d->GetNewer();
			if (!newer)
				return (uint32)-1;
			// older games were told twice as much
			const uint32 size = axfx::WideChorus::MemSize(ChannelsOf(newer->mode), newer->sampleRate);
			return (!SND2 && coreinit::__OSGetProcessSDKVersion() < 21002 ? size * 2 : size) + 148;
		}

		static uint32 OlderSetup(MultiChChorusData* d, bool clear, bool skip)
		{
			return Older(d, [&](auto& effect) -> uint32 {
				using Effect = std::remove_reference_t<decltype(effect)>;
				const axfx::ChorusParams params{d->delay, d->depth, d->rate, d->feedback, d->outGain, d->sendGain};
				if (!d->room.lines || !Effect::AreValid(params))
				{
					OutOfRange("AXFXMultiChChorus");
					Shutdown(d);
					return 0;
				}
				const uint32 rate = SND2 ? (uint32)d->sampleRate : 32000; // snd_user's never looks at it
				effect.Stop();
				if (clear)
					effect.Reset(d->room.Lines(), OLDER_LENGTH, params, rate, rate, rate, skip);
				else
					effect.SetParams(params, rate, rate, skip);
				return 1;
			});
		}

		static uint32 Init(MultiChChorusData* d, uint32 mode, uint32 rate)
		{
			if (mode < 1 || mode > 6)
				mode = 3;
			d->mode = mode;
			d->sampleRate = mode <= 3 ? RateOf(rate) : 0;
			d->room.Forget();
			std::memset(d->room.state, 0, sizeof(d->room.state));
			if (mode <= 3)
			{
				d->room.Reserve(GetMemSize(d));
				return OlderSetup(d, true, false);
			}
			const uint32 sampleRate = SND2 ? RateOf(rate) : rate == 1 || rate == 2 ? 48000 : 32000;
			if (!NewerValid(d) || !d->room.template Reserve2<SND2>(NewerMemSize(mode, sampleRate)))
			{
				OutOfRange("AXFXMultiChChorus");
				d->room.template Release2<SND2>();
				return 0;
			}
			Newer& newer = d->room.template Get<Newer>();
			newer.self = MEMPTR<void>(d).GetMPTR();
			newer.mode = mode;
			newer.sampleRate = sampleRate;
			newer.skip = 0;
			newer.effect.Init(d->room.Lines(), ChannelsOf(mode), sampleRate);
			newer.effect.SetParams(d->delay, d->depth, d->rate, d->feedback, d->outGain, (float)sampleRate);
			newer.magic = Newer::MAGIC;
			return 1;
		}

		static bool NewerValid(const MultiChChorusData* d)
		{
			using axfx::InRange;
			return InRange(d->delay, 0.1f, 50.0f) && InRange(d->depth, 0.1f, 1.0f) && InRange(d->rate, 0.1f, 2.0f) && InRange(d->feedback, 0.1f, 1.0f) && InRange(d->outGain, 0.0f, 1.0f);
		}

		static uint32 Shutdown(MultiChChorusData* d)
		{
			const uint32 mode = d->mode;
			if (mode >= 1 && mode <= 3)
			{
				Older(d, [](auto& effect) { effect.Stop(); });
				d->room.Release();
			}
			else if (Newer* newer = d->GetNewer())
			{
				newer->magic = 0;
				d->room.template Release2<SND2>();
			}
			return 0;
		}

		static uint32 Settings(MultiChChorusData* d)
		{
			return d->mode >= 1 && d->mode <= 3 ? OlderSetup(d, true, true) : 0;
		}

		static uint32 SettingsUpdate(MultiChChorusData* d)
		{
			if (d->mode >= 1 && d->mode <= 3)
				return OlderSetup(d, true, true);
			return d->GetNewer() ? 1 : 0; // its settings are those from Init
		}

		static uint32 SettingsUpdateNoReset(MultiChChorusData* d)
		{
			return d->mode >= 1 && d->mode <= 3 ? OlderSetup(d, false, true) : 0;
		}

		// a list of buses has places for six channels, and four use those of 0, 1, 4 and 2
		template<int N>
		static std::optional<Bus<N>> OlderBus(const Bus<6>* list)
		{
			if (!list)
				return {};
			static constexpr uint8 PLACE[6] = {0, 1, N == 4 ? 4 : 2, N == 4 ? 2 : 3, 4, 5};
			Bus<N> bus;
			for (int c = 0; c < N; c++)
				bus.channel[c] = list->channel[PLACE[c]];
			return bus;
		}

		static void Callback(AuxSamples* aux, MultiChChorusData* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			const uint32 mode = d->mode;
			const sint32 samples = SND2 ? SamplesOf(info) : snd_core::AXGetInputSamplesPerFrame();
			if (mode >= 4 && mode <= 6)
			{
				if (Newer* newer = d->GetNewer())
				{
					HostBlock block(aux->channel, ChannelsOf(newer->mode), samples);
					newer->effect.Process(d->room.Lines(), block);
				}
				return;
			}
			if (mode < 1 || mode > 3 || !d->room.lines)
				return;
			Older(d, [&]<int N>(axfx::Chorus<N>& effect) {
				const auto busIn = OlderBus<N>(d->busIn.GetPtr()), busOut = OlderBus<N>(d->busOut.GetPtr());
				WithBuses<N>(aux->channel, busIn ? &*busIn : nullptr, busOut ? &*busOut : nullptr, [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) { effect.Process(d->room.Lines(), block, in, out); }, samples);
			});
		}
	};
	static_assert(offsetof(MultiChChorusData<true>, delay) == 196 && offsetof(MultiChChorusData<true>, sendGain) == 224);

	template<bool SND2>
	struct MultiChDelayData
	{
		float32be delay; // milliseconds
		float32be feedback;
		float32be lowPass;
		float32be crosstalk;
		float32be inGain;
		uint32be mode; // 1, 2, 3: 2, 4, 6 channels
		uint32be sampleRate;
		Room<144> room;
		float32be maxDelay;

		static uint32 GetMemSize(MultiChDelayData* d)
		{
			if (d->mode < 1 || d->mode > 3)
				return (uint32)-1;
			return axfx::CrossDelay::MemSize(d->mode * 2, axfx::SamplesUp(d->sampleRate, d->maxDelay));
		}

		static uint32 SettingsUpdate(MultiChDelayData* d)
		{
			if (d->mode < 1 || d->mode > 3)
				return 0;
			const axfx::CrossDelayParams params{d->feedback, d->lowPass, d->crosstalk, d->inGain, 0.4f, 0.0f};
			if (!axfx::CrossDelay::AreValid(params) || !axfx::InRange(d->delay, 0.0f, 2000.0f) || !d->room.lines)
			{
				OutOfRange("AXFXMultiChDelay");
				return 0;
			}
			d->room.template Get<axfx::CrossDelay>().SetParams(params, axfx::SamplesUp(d->sampleRate, d->delay), false);
			return 1;
		}

		static uint32 Init(MultiChDelayData* d, uint32 mode, uint32 rate)
		{
			d->mode = mode >= 1 && mode <= 3 ? mode : 3;
			d->sampleRate = RateOf(rate);
			d->maxDelay = 2000.0f;
			if (!d->room.template Reserve2<SND2>(GetMemSize(d)))
				return 0;
			d->room.template Get<axfx::CrossDelay>().Init(d->room.Lines(), d->mode * 2, axfx::SamplesUp(d->sampleRate, d->maxDelay));
			return SettingsUpdate(d);
		}

		static void Shutdown(MultiChDelayData* d)
		{
			d->room.template Release2<SND2>();
		}

		static void Callback(AuxSamples* aux, MultiChDelayData* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			if (d->mode < 1 || d->mode > 3 || !d->room.lines)
				return;
			HostBlock block(aux->channel, d->mode * 2, SND2 ? SamplesOf(info) : snd_core::AXGetInputSamplesPerFrame());
			d->room.template Get<axfx::CrossDelay>().Process(d->room.Lines(), block);
		}
	};
	static_assert(offsetof(MultiChDelayData<true>, maxDelay) == 172);

	template<bool SND2>
	struct MultiChReverbData
	{
		using Effect = axfx::MultiChReverb;
		uint32be earlyMode;
		uint32be lateMode;
		float32be preDelay; // milliseconds
		float32be time;		// seconds
		float32be highRatio;
		float32be diffusion;
		float32be earlyLevel;
		float32be lateLevel;
		float32be inGain;
		uint32be mode; // 1: 6 channels, 2: 2, 3: 4, 4: 6 with more of the room kept apart
		uint32be sampleRate;
		Room<572> room;

		bool HasMode() const
		{
			return mode >= 1 && mode <= 4;
		}

		static uint32 GetMemSize(MultiChReverbData* d)
		{
			if (!d->HasMode())
				return (uint32)-1;
			uint32 size = Effect::MemSize((axfx::RoomMode)(uint32)d->mode, d->sampleRate);
			if (!SND2 && d->mode == 2 && coreinit::__OSGetProcessSDKVersion() < 21002)
				size -= (axfx::SamplesUp(d->sampleRate, axfx::ROOM_LINE_MS) + 1) * sizeof(float); // older games were told too little
			return size;
		}

		static uint32 Update(MultiChReverbData* d, bool reset, bool plain = false)
		{
			const axfx::RoomParams params{d->earlyMode, d->lateMode, d->preDelay, d->time, d->highRatio, d->diffusion, d->earlyLevel, d->lateLevel, d->inGain, 1.0f, 0.4f};
			if (!d->room.lines || !axfx::AreValid(params))
			{
				OutOfRange("AXFXMultiChReverb");
				return 0;
			}
			Effect& effect = d->room.template Get<Effect>();
			effect.SetParams(params, d->sampleRate, plain);
			if (reset && Effect::HasCenter(effect.Mode())) // the others keep their sound, as in the library
				effect.Clear(d->room.Lines());
			return 1;
		}

		static uint32 SettingsUpdate(MultiChReverbData* d) { return d->HasMode() ? Update(d, true) : 0; }
		static uint32 SettingsUpdateNoReset(MultiChReverbData* d) { return d->HasMode() ? Update(d, false) : 0; }

		// AXFXReverbSettingsUpdate
		static uint32 PlainUpdate(MultiChReverbData* d) { return Update(d, true, true); }
		static uint32 PlainUpdateNoReset(MultiChReverbData* d) { return Update(d, false, true); }

		static uint32 Init(MultiChReverbData* d, uint32 mode, uint32 rate)
		{
			d->mode = mode >= 1 && mode <= 4 ? mode : 1;
			d->sampleRate = RateOf(rate);
			if (!d->room.template Reserve2<SND2>(Effect::MemSize((axfx::RoomMode)(uint32)d->mode, d->sampleRate)))
				return 0;
			d->room.template Get<Effect>().Init(d->room.Lines(), (axfx::RoomMode)(uint32)d->mode, d->sampleRate);
			if (Update(d, false))
				return 1;
			Shutdown(d);
			return 0;
		}

		static void Shutdown(MultiChReverbData* d)
		{
			if (d->HasMode())
				d->room.template Release2<SND2>();
		}

		static void Callback(AuxSamples* aux, MultiChReverbData* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			if (!d->HasMode() || !d->room.lines)
				return;
			Effect& effect = d->room.template Get<Effect>();
			HostBlock block(aux->channel, Effect::Channels(effect.Mode()), SND2 ? SamplesOf(info) : snd_core::AXGetInputSamplesPerFrame());
			effect.Process(d->room.Lines(), block);
		}

		static uint32 ParametersPreset(MultiChReverbData* d, uint32 number)
		{
			axfx::RoomParams p;
			const bool found = axfx::RoomPreset(number, p);
			d->earlyMode = p.earlyMode;
			d->lateMode = p.lateMode;
			d->preDelay = p.preDelay;
			d->time = p.time;
			d->highRatio = p.highRatio;
			d->diffusion = p.diffusion;
			d->earlyLevel = p.earlyLevel;
			d->lateLevel = p.lateLevel;
			d->inGain = p.inGain;
			return found;
		}
	};
	static_assert(sizeof(MultiChReverbData<true>) == 616);

	// the older names, each for one of the modes
	template<typename Data, uint32 MODE>
	struct FixedMode
	{
		static uint32 GetMemSize(Data* d) { return Data::GetMemSize(d); }
		static uint32 Init(Data* d)
		{
			Deprecated("AXFX for 2, 4 or 6 channels");
			return Data::Init(d, MODE, 1);
		}
		static void Shutdown(Data* d) { Data::Shutdown(d); }
		static uint32 Settings(Data* d) { return Data::Settings(d); }
		static uint32 SettingsUpdate(Data* d) { return Data::SettingsUpdate(d); }
		static uint32 ParametersPreset(Data* d, uint32 number) { return Data::ParametersPreset(d, number); }
		static void Callback(AuxSamples* aux, Data* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			// 96 samples also at 48 kHz, where that isn't the whole block: these are from the time of 32 kHz
			snd_core::AXAUXCBCHANNELINFO fixed;
			fixed.numChannels = axfx::MAX_CHANNELS; // nobody looks
			fixed.numSamples = 96;
			Data::Callback(aux, d, &fixed);
		}
	};

	/* AXFX2*, only in snduser2. The state is in memory from the allocator, before the lines */

	template<typename Effect, uint32 HEADER>
	struct Holder
	{
		uint32 sampleRate;
		Effect effect;

		static Holder* Create(MEMPTR<void>& where, uint32 linesSize)
		{
			static_assert(sizeof(Holder) <= HEADER && alignof(Holder) <= 4);
			where = Alloc<true>(HEADER + linesSize);
			if (where)
				std::memset(where.GetPtr(), 0, sizeof(Holder));
			return Get(where);
		}

		static Holder* Get(MEMPTR<void>& where)
		{
			return (Holder*)where.GetPtr();
		}

		static void Destroy(MEMPTR<void>& where)
		{
			void* memory = where.GetPtr();
			where = nullptr;
			Free<true>(memory);
		}

		float* Lines()
		{
			return (float*)((uint8*)this + HEADER);
		}
	};

	bool IsModeAndRate(uint32 mode, uint32 rate, uint32 modes = 3)
	{
		return mode >= 1 && mode <= modes && (rate == 1 || rate == 2);
	}

	// What all of them have in common. Data: HEADER, the effect, its lines' size for a mode, Create and Set
	template<typename Data, typename Effect, uint32 HEADER_SIZE, uint32 MODES = 3>
	struct Effect2
	{
		static constexpr uint32 HEADER = HEADER_SIZE;
		using State = Holder<Effect, HEADER>;

		static uint32 GetMemSize(uint32 mode, uint32 rate)
		{
			if constexpr (requires { typename Data::NoLines; })
				return HEADER; // whatever the mode
			return IsModeAndRate(mode, rate, MODES) ? HEADER + Data::LinesSize(mode, RateOf(rate)) : (uint32)-1;
		}

		static uint32 Init(Data* d, uint32 mode, uint32 rate)
		{
			if (!IsModeAndRate(mode, rate, MODES))
				return 0;
			State* state = State::Create(d->state, Data::LinesSize(mode, RateOf(rate)));
			if (!state)
				return 0;
			state->sampleRate = RateOf(rate);
			d->Start(*state, mode);
			if (d->Set(*state))
				return 1;
			Shutdown(d);
			return 0;
		}

		static void Shutdown(Data* d)
		{
			State::Destroy(d->state);
		}

		static uint32 SettingsUpdateNoReset(Data* d)
		{
			State* state = State::Get(d->state);
			return state && d->Set(*state) ? 1 : 0;
		}

		static uint32 SettingsUpdate(Data* d)
		{
			State* state = State::Get(d->state);
			if (!state || !d->Set(*state))
				return 0;
			d->Clear(*state);
			return 1;
		}

		static void Callback(AuxSamples* aux, Data* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			State* state = State::Get(d->state);
			if (!state)
				return;
			HostBlock block(aux->channel, d->Channels(*state), SamplesOf(info));
			if constexpr (requires { state->effect.Process(state->Lines(), block); })
				state->effect.Process(state->Lines(), block);
			else
				state->effect.Process(block);
		}
	};

	constexpr int VOICES_5[4] = {0, 2, 4, 5}; // the LFE isn't one

	struct Chorus2Data : Effect2<Chorus2Data, axfx::Chorus2, 212>
	{
		float32be delay, depth, rate, phase, feedback, wet, dry;
		MEMPTR<void> state;

		static uint32 LinesSize(uint32 mode, uint32 sampleRate) { return axfx::Chorus2::MemSize(VOICES_5[mode], sampleRate); }
		static int Channels(State& s) { return s.effect.Voices(); }
		static void Start(State& s, uint32 mode) { s.effect.Init(s.Lines(), VOICES_5[mode], s.sampleRate); }
		static void Clear(State& s) { s.effect.Clear(s.Lines()); }
		bool Set(State& s)
		{
			const axfx::Chorus2Params p{delay, depth, rate, phase, feedback, wet, dry};
			if (!axfx::Chorus2::AreValid(p))
				return false;
			s.effect.SetParams(p, s.sampleRate);
			return true;
		}
	};
	static_assert(offsetof(Chorus2Data, state) == 28);

	struct FlangerData : Effect2<FlangerData, axfx::Flanger, 208>
	{
		float32be delay, depth, rate, feedback, blend, wet, dry;
		MEMPTR<void> state;

		static uint32 LinesSize(uint32 mode, uint32 sampleRate) { return axfx::Flanger::MemSize(VOICES_5[mode], sampleRate); }
		static int Channels(State& s) { return (s.effect.Voices() + 1) & ~1; }
		static void Start(State& s, uint32 mode) { s.effect.Init(s.Lines(), VOICES_5[mode], s.sampleRate); }
		static void Clear(State& s) { s.effect.Clear(s.Lines()); }
		bool Set(State& s)
		{
			const axfx::FlangerParams p{delay, depth, rate, feedback, blend, wet, dry};
			if (!axfx::Flanger::AreValid(p))
				return false;
			s.effect.SetParams(p, s.sampleRate);
			return true;
		}
	};
	static_assert(offsetof(FlangerData, state) == 28);

	struct PitchShiftData : Effect2<PitchShiftData, axfx::PitchShift, 240>
	{
		float32be semitones, wet, dry;
		MEMPTR<void> state;

		static uint32 LinesSize(uint32 mode, uint32 sampleRate) { return axfx::PitchShift::MemSize(mode * 2, sampleRate); }
		static int Channels(State& s) { return s.effect.Channels(); }
		static void Start(State& s, uint32 mode) { s.effect.Init(s.Lines(), mode * 2, s.sampleRate); }
		static void Clear(State& s) { s.effect.Clear(s.Lines()); }
		bool Set(State& s)
		{
			if (!axfx::PitchShift::AreValid(semitones, wet, dry))
				return false;
			s.effect.SetParams(semitones, wet, dry);
			return true;
		}
	};
	static_assert(offsetof(PitchShiftData, state) == 12);

	struct CompressorData : Effect2<CompressorData, axfx::Compressor, 96>
	{
		float32be threshold, ratio, attack, release;
		uint32be makeUp;
		float32be gain;
		MEMPTR<void> state;

		using NoLines = void;
		static uint32 LinesSize(uint32, uint32) { return 0; }
		static int Channels(State& s) { return s.effect.Channels(); }
		static void Start(State& s, uint32 mode) { s.effect.Init(mode * 2, s.sampleRate); }
		static void Clear(State&) {}
		bool Set(State& s)
		{
			const axfx::CompressorParams p{threshold, ratio, attack, release, makeUp != 0, gain};
			if (!axfx::Compressor::AreValid(p) || makeUp > 1)
				return false;
			s.effect.SetParams(p, s.sampleRate);
			return true;
		}
	};
	static_assert(offsetof(CompressorData, state) == 24);

	struct OverdriveData : Effect2<OverdriveData, axfx::Overdrive, 112>
	{
		float32be drive;
		uint32be type;
		float32be level, tone, dry;
		MEMPTR<void> state;

		using NoLines = void;
		static uint32 LinesSize(uint32, uint32) { return 0; }
		static int Channels(State& s) { return (s.effect.Voices() + 1) & ~1; }
		static void Start(State& s, uint32 mode) { s.effect.Init(VOICES_5[mode]); }
		static void Clear(State&) {}
		bool Set(State& s)
		{
			const axfx::OverdriveParams p{drive, type, level, tone, dry};
			if (!axfx::Overdrive::AreValid(p))
				return false;
			s.effect.SetParams(p, s.sampleRate);
			return true;
		}
	};
	static_assert(offsetof(OverdriveData, state) == 20);

	// modes 1 and 4: 6 channels, 2 and 5: 2, 3 and 6: 4
	axfx::Reverb2Mode Reverb2ModeOf(uint32 mode)
	{
		return mode % 3 == 1 ? axfx::Reverb2Mode::Six : mode % 3 == 2 ? axfx::Reverb2Mode::Two : axfx::Reverb2Mode::Four;
	}

	struct Reverb2Data : Effect2<Reverb2Data, axfx::Reverb2, 460, 6>
	{
		float32be inGain;
		uint32be earlyMode, lateMode;
		float32be preDelay, time, highRatio, diffusion, earlyLevel, lateLevel, wet, dry;
		MEMPTR<void> state;

		static uint32 LinesSize(uint32 mode, uint32 sampleRate) { return axfx::Reverb2::MemSize(Reverb2ModeOf(mode), sampleRate); }
		static int Channels(State& s) { return (int)s.effect.Mode(); }
		void Start(State& s, uint32 mode)
		{
			s.effect.Init(s.Lines(), Reverb2ModeOf(mode), s.sampleRate);
			s.effect.SetMix(wet, dry);
		}
		static void Clear(State& s)
		{
			if (s.effect.Mode() == axfx::Reverb2Mode::Six) // the others keep their sound, as in the library
				s.effect.Clear(s.Lines());
		}
		bool Set(State& s)
		{
			const axfx::RoomParams p{earlyMode, lateMode, preDelay, time, highRatio, diffusion, earlyLevel, lateLevel, inGain, wet, dry};
			if (!axfx::AreValid(p))
				return false;
			s.effect.SetParams(p, s.sampleRate);
			return true;
		}

		static uint32 ParametersPreset(Reverb2Data* d, uint32 number)
		{
			if (!d)
				return 0;
			axfx::RoomParams p;
			const bool found = axfx::RoomPreset(number, p);
			d->inGain = p.inGain;
			d->earlyMode = p.earlyMode;
			d->lateMode = p.lateMode;
			d->preDelay = p.preDelay;
			d->time = p.time;
			d->highRatio = p.highRatio;
			d->diffusion = p.diffusion;
			d->earlyLevel = p.earlyLevel;
			d->lateLevel = p.lateLevel;
			d->wet = p.wet;
			d->dry = p.dry;
			return found;
		}
	};
	static_assert(offsetof(Reverb2Data, state) == 44);

	struct I3dl2Data : Effect2<I3dl2Data, axfx::ReverbI3dl2, 612, 6>
	{
		sint32be room, roomHigh;
		float32be decay, highRatio;
		sint32be reflections;
		float32be reflectionsDelay;
		sint32be reverb;
		float32be reverbDelay, diffusion, density, highFrequency, wet, dry;
		MEMPTR<void> state;

		static uint32 LinesSize(uint32 mode, uint32 sampleRate) { return axfx::ReverbI3dl2::MemSize(Reverb2ModeOf(mode), sampleRate); }
		static int Channels(State& s) { return (int)s.effect.Mode(); }
		static void Start(State& s, uint32 mode) { s.effect.Init(s.Lines(), Reverb2ModeOf(mode), s.sampleRate); }
		static void Clear(State& s) { s.effect.Clear(s.Lines()); }
		bool Set(State& s)
		{
			const axfx::I3dl2Params p{room, roomHigh, decay, highRatio, reflections, reflectionsDelay, reverb, reverbDelay, diffusion, density, highFrequency, wet, dry};
			if (!axfx::ReverbI3dl2::AreValid(p))
				return false;
			s.effect.SetParams(s.Lines(), p, s.sampleRate);
			return true;
		}

		static uint32 ParametersPreset(I3dl2Data* d, uint32 number)
		{
			axfx::RoomParams p;
			if (!d || !axfx::RoomPreset(number, p))
				return 0;
			const auto level = [](float gain) { return gain > 0.0f ? (sint32)(2000.0f * std::log10(gain)) : -10000; };
			d->room = level(p.inGain);
			d->roomHigh = 0;
			d->decay = p.time;
			d->highRatio = p.highRatio;
			d->reflections = level(p.earlyLevel);
			d->reflectionsDelay = 0.001f * p.preDelay;
			d->reverb = level(p.lateLevel);
			d->reverbDelay = p.earlyMode == 0 ? 0.012f : p.earlyMode == 1 ? 0.04f : p.earlyMode == 4 ? 0.0f : 0.05f;
			d->diffusion = 100.0f * (1.0f - p.diffusion);
			d->density = p.lateMode == 1 || p.lateMode == 4 ? 69.0f : p.lateMode == 2 ? 0.0f : 61.0f;
			d->highFrequency = 5000.0f;
			d->wet = 0.45f;
			d->dry = 0.0f;
			return 1;
		}
	};
	static_assert(offsetof(I3dl2Data, state) == 52);

	struct Delay2Data
	{
		using State = Holder<axfx::CrossDelay, 176>;
		float32be delay; // milliseconds
		float32be inGain;
		float32be feedback;
		float32be lowPass;
		float32be crosstalk;
		float32be wet;
		float32be dry;
		MEMPTR<void> state;
		float32be maxDelay;

		static uint32 ChannelsOf(uint32 mode)
		{
			return mode == 1 ? 2 : mode == 2 ? 4 : 6;
		}

		static uint32 LinesSize(const Delay2Data* d, uint32 channels, uint32 sampleRate)
		{
			return axfx::CrossDelay::MemSize(channels, axfx::SamplesDown(sampleRate, d->maxDelay));
		}

		static uint32 GetMemSize(Delay2Data* d, uint32 mode, uint32 rate)
		{
			if (!IsModeAndRate(mode, rate))
				return (uint32)-1;
			return 176 + LinesSize(d, ChannelsOf(mode), RateOf(rate));
		}

		static uint32 Start(Delay2Data* d, uint32 channels, uint32 sampleRate)
		{
			d->state = nullptr;
			State* state = axfx::InRange(d->maxDelay, 0.0f, 60000.0f) ? State::Create(d->state, LinesSize(d, channels, sampleRate)) : nullptr;
			if (!state)
				return 0;
			state->sampleRate = sampleRate;
			state->effect.Init(state->Lines(), channels, axfx::SamplesDown(sampleRate, d->maxDelay));
			if (SettingsUpdateNoReset(d))
				return 1;
			Shutdown(d);
			return 0;
		}

		static uint32 Init(Delay2Data* d, uint32 mode, uint32 rate)
		{
			return Start(d, ChannelsOf(mode), RateOf(rate));
		}

		// with another longest delay
		static uint32 Settings(Delay2Data* d)
		{
			State* state = State::Get(d->state);
			if (!state)
				return 0;
			const uint32 channels = state->effect.Channels(), sampleRate = state->sampleRate;
			Shutdown(d);
			return Start(d, channels, sampleRate);
		}

		static uint32 SettingsUpdateNoReset(Delay2Data* d)
		{
			State* state = State::Get(d->state);
			const axfx::CrossDelayParams p{d->feedback, d->lowPass, d->crosstalk, d->inGain, d->wet, d->dry};
			if (!state || !axfx::CrossDelay::AreValid(p) || !axfx::InRange(d->delay, 0.0f, d->maxDelay) || !axfx::InRange(d->wet, 0.0f, 1.0f) || !axfx::InRange(d->dry, 0.0f, 1.0f))
				return 0;
			state->effect.SetParams(p, axfx::SamplesDown(state->sampleRate, d->delay), true);
			return 1;
		}

		static uint32 SettingsUpdate(Delay2Data* d)
		{
			return SettingsUpdateNoReset(d);
		}

		static void Shutdown(Delay2Data* d)
		{
			State::Destroy(d->state);
		}

		static void Callback(AuxSamples* aux, Delay2Data* d, const snd_core::AXAUXCBCHANNELINFO* info)
		{
			State* state = State::Get(d->state);
			if (!state)
				return;
			HostBlock block(aux->channel, state->effect.Channels(), SamplesOf(info));
			state->effect.Process(state->Lines(), block);
		}
	};
	static_assert(offsetof(Delay2Data, state) == 28 && offsetof(Delay2Data, maxDelay) == 32);

	/* the parts the library is built from, which it exports too: a line of floats or of pairs, and an all-pass */

	// a pair is in both halves of a register, which the usual way to pass arguments doesn't know
	struct Pair
	{
		float a, b;
	};

	Pair operator+(Pair x, Pair y) { return {x.a + y.a, x.b + y.b}; }
	Pair operator-(Pair x, Pair y) { return {x.a - y.a, x.b - y.b}; }
	Pair operator*(float k, Pair x) { return {k * x.a, k * x.b}; }

	// rounded once, as the console's processor does
	float Mix(float a, float b, float share) { return std::fma(share, b - a, a); }
	Pair Mix(Pair a, Pair b, float share) { return {Mix(a.a, b.a, share), Mix(a.b, b.b, share)}; }

	template<typename T>
	T ArgumentOf(PPCInterpreter_t* hCPU)
	{
		if constexpr (std::is_same_v<T, Pair>)
			return {(float)hCPU->fpr[1].fp0, (float)hCPU->fpr[1].fp1};
		else
			return (float)hCPU->fpr[1].fp0;
	}

	void Return(PPCInterpreter_t* hCPU, Pair v)
	{
		hCPU->fpr[1].fp0 = v.a;
		hCPU->fpr[1].fp1 = v.b;
		hCPU->instructionPointer = hCPU->spr.LR;
	}

	void Return(PPCInterpreter_t* hCPU, float v)
	{
		Return(hCPU, Pair{v, v});
	}

	template<typename T>
	T Load(const float32be* from)
	{
		if constexpr (std::is_same_v<T, Pair>)
			return {from[0], from[1]};
		else
			return from[0];
	}

	void Store(float32be* to, float v)
	{
		*to = v;
	}

	void Store(float32be* to, Pair v)
	{
		to[0] = v.a;
		to[1] = v.b;
	}

	template<bool SND2, typename T>
	struct LineData
	{
		static constexpr sint32 FLOATS = sizeof(T) / sizeof(float);
		uint32be kind; // 0: none, 1: line, 2: all-pass
		sint32be length;
		MEMPTR<float32be> data;
		sint32be delay;
		sint32be write;
		sint32be read;
		float32be coef;

		float32be* At(sint32 index)
		{
			return data.GetPtr() + index * FLOATS;
		}

		// the place 'back' behind the write position
		sint32 Behind(sint32 back)
		{
			const sint32 n = length;
			if (n <= 0)
				return 0;
			const sint32 at = (sint32)(((sint64)(sint32)write - back) % n);
			return at < 0 ? at + n : at;
		}

		static LineData* Self(PPCInterpreter_t* hCPU)
		{
			return MEMPTR<LineData>(hCPU->gpr[3]).GetPtr();
		}

		static void Clear(LineData* d)
		{
			if (d->data && d->length > 0)
				std::memset(d->data.GetPtr(), 0, (size_t)(sint32)d->length * sizeof(T));
		}

		static uint32 Initialize(LineData* d, sint32 max)
		{
			d->data = (float32be*)Alloc<SND2>((uint32)(max + 1) * sizeof(T));
			if (!d->data)
				return 0;
			d->kind = 1;
			d->length = max + 1;
			d->write = 0;
			Clear(d);
			SetDelay(d, max);
			return 1;
		}

		static void Free(LineData* d)
		{
			if (d->data)
				ps5effects::Free<SND2>(d->data.GetPtr());
			d->kind = 0;
			d->length = 0;
			d->data = nullptr;
			d->delay = 0;
			d->write = 0;
			d->read = 0;
		}

		static sint32 GetMaximumDelay(LineData* d) { return d->length - 1; }
		static sint32 GetDelay(LineData* d) { return d->delay; }
		static void SetDelay(LineData* d, sint32 delay)
		{
			d->delay = delay;
			d->read = d->Behind(delay);
		}

		T Tick(T in)
		{
			Store(At(write), in);
			write = write + 1 >= length ? 0 : write + 1;
			const T out = Load<T>(At(read));
			read = read + 1 >= length ? 0 : read + 1;
			return out;
		}

		static void Tick(PPCInterpreter_t* hCPU)
		{
			Return(hCPU, Self(hCPU)->Tick(ArgumentOf<T>(hCPU)));
		}

		static void NextOut(PPCInterpreter_t* hCPU)
		{
			LineData* d = Self(hCPU);
			Return(hCPU, Load<T>(d->At(d->read)));
		}

		static void TapOut(PPCInterpreter_t* hCPU)
		{
			LineData* d = Self(hCPU);
			Return(hCPU, Load<T>(d->At(d->Behind((sint32)hCPU->gpr[4] + 1))));
		}

		static void TapOutInterpolate(PPCInterpreter_t* hCPU)
		{
			LineData* d = Self(hCPU);
			const double delay = hCPU->fpr[1].fp0;
			const sint32 whole = (sint32)delay;
			const T a = Load<T>(d->At(d->Behind(whole + 1))), b = Load<T>(d->At(d->Behind(whole + 2)));
			Return(hCPU, Mix(a, b, (float)(delay - whole)));
		}

		/* all-pass */

		static uint32 AllPassInitialize(LineData* d, sint32 max, float coef)
		{
			if (!Initialize(d, max))
				return 0;
			d->kind = 2;
			d->coef = coef;
			return 1;
		}

		static void AllPassFree(LineData* d)
		{
			Free(d);
			d->coef = 0.0f;
		}

		static void AllPassSetCoef(LineData* d, float coef) { d->coef = coef; }

		static void AllPassTick(PPCInterpreter_t* hCPU)
		{
			LineData* d = Self(hCPU);
			const float coef = d->coef;
			const T z = Load<T>(d->At(d->read));
			const T k = ArgumentOf<T>(hCPU) - coef * z;
			d->Tick(k);
			Return(hCPU, coef * k + z);
		}
	};

	// two taps of lines of floats as a pair: from two lines, or from one
	template<bool SND2>
	void DualTapOut(PPCInterpreter_t* hCPU)
	{
		using Data = LineData<SND2, float>;
		Data *a = MEMPTR<Data>(hCPU->gpr[3]).GetPtr(), *b = MEMPTR<Data>(hCPU->gpr[4]).GetPtr();
		Return(hCPU, Pair{*a->At(a->Behind((sint32)hCPU->gpr[5] + 1)), *b->At(b->Behind((sint32)hCPU->gpr[6] + 1))});
	}

	template<bool SND2>
	void SingleTapOut(PPCInterpreter_t* hCPU)
	{
		using Data = LineData<SND2, float>;
		Data* a = MEMPTR<Data>(hCPU->gpr[3]).GetPtr();
		Return(hCPU, Pair{*a->At(a->Behind((sint32)hCPU->gpr[4] + 1)), *a->At(a->Behind((sint32)hCPU->gpr[5] + 1))});
	}

	// AXFX2_PS_Delay_*: the same line of pairs, with pointers in place of positions
	struct PointerLineData
	{
		MEMPTR<float32be> base;
		MEMPTR<float32be> last;
		uint32be max;
		MEMPTR<float32be> write;
		MEMPTR<float32be> read;
		uint32be delay;

		static PointerLineData* Self(PPCInterpreter_t* hCPU)
		{
			return MEMPTR<PointerLineData>(hCPU->gpr[3]).GetPtr();
		}

		static uint32 SetDelay(PointerLineData* d, uint32 delay)
		{
			if (delay > d->max)
				return 0;
			const uint32 at = (uint32)(d->read.GetPtr() - d->base.GetPtr()) / 2;
			d->write = d->base.GetPtr() + (at + delay) % (d->max + 1) * 2;
			d->delay = delay;
			return 1;
		}

		static void Clear(PointerLineData* d)
		{
			if (d->base)
				std::memset(d->base.GetPtr(), 0, d->delay * sizeof(Pair));
		}

		static uint32 Initialize(PointerLineData* d, uint32 max)
		{
			d->base = (float32be*)Alloc<true>((max + 1) * sizeof(Pair));
			if (!d->base)
				return 0;
			d->max = max;
			d->read = d->base;
			d->last = d->base.GetPtr() + max * 2;
			SetDelay(d, max);
			Clear(d);
			return 1;
		}

		static void Free(PointerLineData* d)
		{
			if (d->base)
				ps5effects::Free<true>(d->base.GetPtr());
			*d = {};
		}

		static uint32 GetDelay(PointerLineData* d) { return d->delay; }
		static uint32 GetMaximumDelay(PointerLineData* d) { return d->max; }

		static void NextOut(PPCInterpreter_t* hCPU)
		{
			Return(hCPU, Load<Pair>(Self(hCPU)->read.GetPtr()));
		}

		static void Tick(PPCInterpreter_t* hCPU)
		{
			PointerLineData* d = Self(hCPU);
			Store(d->write.GetPtr(), ArgumentOf<Pair>(hCPU));
			const Pair out = Load<Pair>(d->read.GetPtr());
			d->write = d->write.GetPtr() + 2;
			if (d->write.GetPtr() > d->last.GetPtr())
				d->write = d->base;
			d->read = d->read.GetPtr() + 2;
			if (d->read.GetPtr() > d->last.GetPtr())
				d->read = d->base;
			Return(hCPU, out);
		}
	};
	static_assert(sizeof(PointerLineData) == 24);

#define FX_LIBRARY (SND2 ? "snduser2" : "snd_user")
#define FX_EXPORT_AS(func, name) cafeExportRegisterFunc(func, FX_LIBRARY, name, LogType::SoundAPI)
#define FX_EXPORT(type, name, func) FX_EXPORT_AS(type::func, name #func)
#define FX_RAW(func, name) osLib_addFunction(FX_LIBRARY, name, (func))

	template<bool SND2>
	void RegisterParts()
	{
		using Line = LineData<SND2, float>;
		using PairLine = LineData<SND2, Pair>;
		static_assert(sizeof(Line) == 28);
#define FX_LINE(type, name) \
	FX_EXPORT(type, name, Initialize); \
	FX_EXPORT(type, name, Free); \
	FX_EXPORT(type, name, Clear); \
	FX_EXPORT(type, name, SetDelay); \
	FX_EXPORT(type, name, GetDelay); \
	FX_EXPORT(type, name, GetMaximumDelay); \
	FX_RAW(type::NextOut, name "NextOut"); \
	FX_RAW(static_cast<void (*)(PPCInterpreter_t*)>(&type::Tick), name "Tick")
		FX_LINE(Line, "AXFX_Delay_");
		FX_LINE(PairLine, "AXFX_PS_Delay_");
		FX_RAW(Line::TapOut, "AXFX_Delay_TapOut");
		FX_RAW(Line::TapOutInterpolate, "AXFX_Delay_TapOut_Interpolate");
		FX_RAW(PairLine::TapOut, "AXFX_PS_Delay_TapOut");
		FX_RAW(PairLine::TapOutInterpolate, "AXFX_PS_Delay_TapOut_Interpolate");
		FX_RAW(DualTapOut<SND2>, "AXFX_PS_Dual_Delay_TapOut");
		FX_RAW(SingleTapOut<SND2>, "AXFX_PS_Single_Delay_TapOut");
		FX_EXPORT_AS(Line::AllPassInitialize, "AXFX_AllPass_Initialize");
		FX_EXPORT_AS(Line::AllPassFree, "AXFX_AllPass_Free");
		FX_EXPORT_AS(Line::AllPassSetCoef, "AXFX_AllPass_SetCoef");
		FX_EXPORT_AS(Line::GetDelay, "AXFX_AllPass_GetLen");
		FX_RAW(Line::AllPassTick, "AXFX_AllPass_Tick");
		if constexpr (SND2)
		{
			FX_LINE(PointerLineData, "AXFX2_PS_Delay_");
		}
#undef FX_LINE
		FX_EXPORT_AS(SetMemAllocFns<SND2>, "AXFX2SetMemAllocFns");
		FX_EXPORT_AS(GetMemAllocFns<SND2>, "AXFX2GetMemAllocFns");
	}

	template<bool SND2>
	void RegisterEffects()
	{
		// an effect for Dolby Pro Logic II has its name at the end
#define FX_EFFECT(type, name, end) \
	FX_EXPORT_AS(type::GetMemSize, name "GetMemSize" end); \
	FX_EXPORT_AS(type::Init, name "Init" end); \
	FX_EXPORT_AS(type::Settings, name "Settings" end); \
	FX_EXPORT_AS(type::Shutdown, name "Shutdown" end); \
	FX_EXPORT_AS(type::Callback, name "Callback" end)
#define FX_EFFECT_EXP(type, name, end) \
	FX_EFFECT(type, name, end); \
	FX_EXPORT_AS(type::SettingsUpdate, name "SettingsUpdate" end)
		FX_EFFECT(ChorusData<3>, "AXFXChorus", "");
		FX_EFFECT_EXP(ChorusExpData<3>, "AXFXChorusExp", "");
		FX_EFFECT(ChorusData<4>, "AXFXChorus", "Dpl2");
		FX_EFFECT_EXP(ChorusExpData<4>, "AXFXChorusExp", "Dpl2");
		FX_EFFECT(DelayDpl2Data, "AXFXDelay", "Dpl2");
		FX_EFFECT_EXP(DelayExpDpl2Data, "AXFXDelayExp", "Dpl2");
		FX_EFFECT(ReverbDpl2Data<true>, "AXFXReverbHi", "Dpl2");
		FX_EFFECT_EXP(ReverbExpDpl2Data<true>, "AXFXReverbHiExp", "Dpl2");
		FX_EFFECT(ReverbDpl2Data<false>, "AXFXReverbStd", "Dpl2");
		FX_EFFECT_EXP(ReverbExpDpl2Data<false>, "AXFXReverbStdExp", "Dpl2");
#undef FX_EFFECT_EXP
#undef FX_EFFECT

#define FX_MULTI(type, name) \
	FX_EXPORT(type, name, GetMemSize); \
	FX_EXPORT(type, name, Init); \
	FX_EXPORT(type, name, Shutdown); \
	FX_EXPORT(type, name, SettingsUpdate); \
	FX_EXPORT(type, name, Callback)
		using Chorus = MultiChChorusData<SND2>;
		using Delay = MultiChDelayData<SND2>;
		using Reverb = MultiChReverbData<SND2>;
		FX_MULTI(Chorus, "AXFXMultiChChorus");
		FX_EXPORT(Chorus, "AXFXMultiChChorus", Settings);
		FX_EXPORT(Chorus, "AXFXMultiChChorus", SettingsUpdateNoReset);
		FX_MULTI(Delay, "AXFXMultiChDelay");
		FX_EXPORT_AS(Delay::SettingsUpdate, "AXFXMultiChDelaySettingsUpdateNoReset");
		FX_MULTI(Reverb, "AXFXMultiChReverb");
		FX_EXPORT(Reverb, "AXFXMultiChReverb", SettingsUpdateNoReset);
		FX_EXPORT(Reverb, "AXFXMultiChReverb", ParametersPreset);
		FX_EXPORT_AS(Reverb::PlainUpdate, "AXFXReverbSettingsUpdate");
		FX_EXPORT_AS(Reverb::PlainUpdateNoReset, "AXFXReverbSettingsUpdateNoReset");
#define FX_FIXED(data, mode, name) \
	{ \
		using Fixed = FixedMode<data, mode>; \
		FX_MULTI(Fixed, name); \
		if constexpr (requires { &data::Settings; }) \
			FX_EXPORT_AS(data::Settings, name "Settings"); \
		if constexpr (requires { &data::ParametersPreset; }) \
			FX_EXPORT_AS(data::ParametersPreset, name "ParametersPreset"); \
	}
		FX_FIXED(Chorus, 1, "AXFX2chChorus");
		FX_FIXED(Chorus, 2, "AXFX4chChorus");
		FX_FIXED(Chorus, 3, "AXFX6chChorus");
		FX_FIXED(Delay, 1, "AXFX2chMultiDelay");
		FX_FIXED(Delay, 2, "AXFX4chMultiDelay");
		FX_FIXED(Delay, 3, "AXFX6chMultiDelay");
		FX_FIXED(Reverb, 1, "AXFX6chReverb");
		FX_FIXED(Reverb, 2, "AXFX2chReverb");
		FX_FIXED(Reverb, 3, "AXFX4chReverb");
		FX_FIXED(Reverb, 4, "AXFX6ch6chReverb");
#undef FX_FIXED

		if constexpr (SND2)
		{
			FX_MULTI(Chorus2Data, "AXFX2Chorus");
			FX_EXPORT(Chorus2Data, "AXFX2Chorus", SettingsUpdateNoReset);
			FX_MULTI(FlangerData, "AXFX2Flanger");
			FX_EXPORT(FlangerData, "AXFX2Flanger", SettingsUpdateNoReset);
			FX_MULTI(PitchShiftData, "AXFX2Pitchshift");
			FX_EXPORT(PitchShiftData, "AXFX2Pitchshift", SettingsUpdateNoReset);
			FX_MULTI(CompressorData, "AXFX2Compressor");
			FX_MULTI(OverdriveData, "AXFX2Overdrive");
			FX_MULTI(Delay2Data, "AXFX2Delay");
			FX_EXPORT(Delay2Data, "AXFX2Delay", Settings);
			FX_EXPORT(Delay2Data, "AXFX2Delay", SettingsUpdateNoReset);
			FX_MULTI(Reverb2Data, "AXFX2Reverb");
			FX_EXPORT(Reverb2Data, "AXFX2Reverb", SettingsUpdateNoReset);
			FX_EXPORT(Reverb2Data, "AXFX2Reverb", ParametersPreset);
			FX_MULTI(I3dl2Data, "AXFX2ReverbI3dl2");
			FX_EXPORT(I3dl2Data, "AXFX2ReverbI3dl2", SettingsUpdateNoReset);
			FX_EXPORT(I3dl2Data, "AXFX2ReverbI3dl2", ParametersPreset);
		}
#undef FX_MULTI
	}
} // namespace ps5effects

void PS5SoundEffectsMore_Register()
{
	ps5effects::s_alloc2 = nullptr;
	ps5effects::s_free2 = nullptr;
	ps5effects::RegisterParts<false>();
	ps5effects::RegisterParts<true>();
	ps5effects::RegisterEffects<false>();
	ps5effects::RegisterEffects<true>();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
void PS5SoundEffectsMore_State(PS5StateStream& s)
{
	s.Pod(ps5effects::s_alloc2);
	s.Pod(ps5effects::s_free2);
}
#endif
