// Cemu-PS5: snd_user's articulated sounds (AXART). A sound is a voice with a list of articulators: pan, pitch and level, fixed, on an
// envelope or on an LFO, a low-pass, a position in space, the remotes' levels. AXARTServiceSounds, once per audio frame, sums them up
// and sets the voice and its mixer channel. Own code; the tables are computed.
//
// Copyright (C) 2026 Press5elect
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/OS/libs/snd_core/ax_internal.h"
#include "Cafe/OS/libs/snd_user/snd_user.h"
#include "Cafe/SaveState/StateStream.h"

using namespace snd_core;

// snd_user.cpp
namespace snd_user
{
	struct MixControl
	{
		sint16be aux[AX_AUX_BUS_COUNT];
		sint16be pan;
		sint16be span;
		sint16be fader;
		sint16be lfe;
	};
	void MIXSetFader(AXVPB* voice, sint32 fader);
	void MIXSetPan(AXVPB* voice, sint32 pan);
	void MIXSetSPan(AXVPB* voice, sint32 span);
	void MIXSetDeviceAux(AXVPB* voice, uint32 device, uint32 index, uint32 bus, sint32 aux);
	void MIXDRCSetAux(AXVPB* voice, sint32 aux);
	void MIXDRCSetFader(AXVPB* voice, sint32 fader);
	void MIXDRCSetPan(AXVPB* voice, sint32 pan);
	void MIXDRCSetSPan(AXVPB* voice, sint32 span);
	void MIXDRCInitVoice(AXVPB* voice, uint32 index, uint32 flags, sint32 aux, sint32 pan, sint32 span, sint32 fader);
	void MIXRmtSetVolumes(AXVPB* voice, uint32 mode, sint32 fader0, sint32 fader1, sint32 fader2, sint32 fader3, sint32 aux0, sint32 aux1, sint32 aux2, sint32 aux3);
} // namespace snd_user

namespace snd_user::art
{
	enum class Type : uint32
	{
		Position = 1, // "3D"
		Panning,
		Itd,
		SrcType,
		Pitch,
		PitchEnv,
		PitchMod,
		Volume,
		AuxAVolume,
		AuxBVolume,
		AuxCVolume,
		VolumeEnv,
		AuxAVolumeEnv,
		AuxBVolumeEnv,
		AuxCVolumeEnv,
		VolumeMod,
		AuxAVolumeMod,
		AuxBVolumeMod,
		AuxCVolumeMod,
		Lpf,
		Fader,
		Rmt,
		RmtFader = 24,
		RmtAuxVolume,
		Drc, // snduser2 only
	};

	// levels and pitches are 16.16 fixed point: tenths of a decibel, cents
	constexpr sint32 SILENT = -960 * 0x10000;

	constexpr uint32 WAVE_LENGTH = 64;

	struct Lfo
	{
		/* +0x00 */ MEMPTR<float32be> wave;
		/* +0x04 */ uint32be length;
		/* +0x08 */ float32be delta; // samples of the wave per call
		/* +0x0C */ uint32be index;
		/* +0x10 */ float32be counter;
		/* +0x14 */ float32be previous;
		/* +0x18 */ float32be next;
		/* +0x1C */ float32be output;
	};
	static_assert(sizeof(Lfo) == 0x20);

	struct Articulator
	{
		/* +0x00 */ MEMPTR<Articulator> next;
		/* +0x04 */ uint32be type;
	};

	struct Position : Articulator
	{
		/* +0x08 */ float32be azimuth;	 // radians
		/* +0x0C */ float32be elevation;
		/* +0x10 */ float32be distance;
		/* +0x14 */ float32be velocity;
		/* +0x18 */ uint32be changed; // set by the title
		/* +0x1C */ uint8be pan;
		/* +0x1D */ uint8be span;
		/* +0x1E */ uint8be srcType;
		/* +0x1F */ uint8be padding;
		/* +0x20 */ uint16be delayLeft;
		/* +0x22 */ uint16be delayRight;
		/* +0x24 */ float32be pitch;
		/* +0x28 */ sint32be volume;
	};
	static_assert(sizeof(Position) == 0x2C);

	struct Panning : Articulator
	{
		/* +0x08 */ uint8be pan;
		/* +0x09 */ uint8be span;
	};

	struct Itd : Articulator
	{
		/* +0x08 */ uint16be left;
		/* +0x0A */ uint16be right;
	};

	struct SrcType : Articulator
	{
		/* +0x08 */ uint8be type8;
	};

	struct Level : Articulator // volume, send, fader, pitch
	{
		/* +0x08 */ sint32be value;
	};

	struct Envelope : Articulator
	{
		/* +0x08 */ sint32be delta;
		/* +0x0C */ sint32be target;
		/* +0x10 */ sint32be value;
	};

	struct Modulation : Articulator
	{
		/* +0x08 */ Lfo lfo;
		/* +0x28 */ sint32be depth;
	};
	static_assert(sizeof(Modulation) == 0x2C);

	struct LowPass : Articulator
	{
		/* +0x08 */ uint32be start;
		/* +0x0C */ uint32be frequency; // 0 (16 kHz) to 23 (80 Hz)
		/* +0x10 */ uint32be changed;
	};

	struct Switch : Articulator // remotes, GamePad
	{
		/* +0x08 */ uint16be on;
	};

	struct RemoteLevels : Articulator
	{
		/* +0x08 */ sint32be value[AX_MAX_NUM_BUS];
	};

	struct Sound
	{
		/* +0x00 */ MEMPTR<Sound> next;
		/* +0x04 */ MEMPTR<Sound> prev;
		/* +0x08 */ MEMPTR<AXVPB> voice;
		/* +0x0C */ float32be sampleRate;
		/* +0x10 */ MEMPTR<Articulator> articulators;
	};
	static_assert(sizeof(Sound) == 0x14);

	/* data exports */

	static COSStaticData s_staticData;
	static CafeStaticVar<coreinit::OSMutex> s_mutex{s_staticData}; // ArticulationMutex: guards the list of sounds
	static CafeStaticVar<float32be, WAVE_LENGTH> s_sine{s_staticData};
	static CafeStaticVar<float32be, WAVE_LENGTH> s_square{s_staticData};
	static CafeStaticVar<float32be, WAVE_LENGTH> s_saw{s_staticData};
	static CafeStaticVar<float32be, WAVE_LENGTH> s_reverseSaw{s_staticData};
	static CafeStaticVar<float32be, WAVE_LENGTH> s_triangle{s_staticData};
	static CafeStaticVar<float32be, WAVE_LENGTH> s_noise{s_staticData};
	static uint32 s_mapped = 0;

	static Sound* s_sounds = nullptr; // the newest first
	static float s_distanceScale = 40.0f;
	static float s_dopplerScale = 20.0f;

	// the library's tables have this many decimals
	static float Decimals(double value, double scale)
	{
		return (float)(std::floor(value * scale + 0.5) / scale);
	}

	static void MakeWaves()
	{
		uint32 random = 0x2545F491;
		for (uint32 i = 0; i < WAVE_LENGTH; ++i)
		{
			const float ramp = (float)i / 32.0f; // 0..2
			s_sine[i] = Decimals(std::sin(i * 2.0 * M_PI / WAVE_LENGTH), 100000.0);
			s_square[i] = i < WAVE_LENGTH / 2 ? 1.0f : -1.0f;
			s_saw[i] = ramp - 1.0f;
			s_reverseSaw[i] = 1.0f - ramp;
			s_triangle[i] = i <= 16 ? 2.0f * ramp : i <= 48 ? 2.0f - 2.0f * ramp : 2.0f * ramp - 4.0f;
			random ^= random << 13, random ^= random >> 17, random ^= random << 5;
			s_noise[i] = (float)(sint32)(random >> 8) / 8388608.0f - 1.0f; // not the library's numbers
		}
	}

	/* articulators */

	template<typename T>
	static T* Init(T* a, Type type) // the link is set when it's added to a sound
	{
		a->type = (uint32)type;
		return a;
	}

	// the console's conversion: towards zero, saturated
	static sint32 ToInt(float value)
	{
		if (value >= 2147483648.0f)
			return std::numeric_limits<sint32>::max();
		return value > -2147483648.0f ? (sint32)value : std::numeric_limits<sint32>::min(); // NaN too
	}

	static uint32 ToUint(float value)
	{
		return value >= 2147483648.0f ? (uint32)ToInt(value - 2147483648.0f) + 0x80000000u : (uint32)ToInt(value);
	}

	void AXARTInitLfo(Lfo* lfo, float32be* wave, uint32 length, float rate)
	{
		*lfo = {};
		lfo->wave = wave;
		lfo->length = length;
		lfo->delta = rate * 0.6f;
	}

	// one step along the wave, linear between two of its samples
	void AXARTLfo(Lfo* lfo)
	{
		float counter = (float)lfo->counter + (float)lfo->delta;
		if (counter >= 1.0f)
		{
			const uint32 steps = ToUint(counter);
			const uint32 length = lfo->length;
			const uint32 index = length != 0 ? ((uint32)lfo->index + steps) % length : 0;
			counter -= (float)steps;
			lfo->index = index;
			lfo->previous = lfo->next;
			lfo->next = lfo->wave.GetPtr() ? (float)lfo->wave.GetPtr()[index] : 0.0f;
		}
		lfo->counter = counter;
		const float previous = lfo->previous;
		lfo->output = -std::fma(counter, previous - (float)lfo->next, -previous);
	}

	static void AdvanceEnvelope(Envelope* e)
	{
		const sint32 target = e->target, delta = e->delta;
		if ((sint32)e->value == target)
			return;
		sint32 value = (sint32)((uint32)(sint32)e->value + (uint32)delta);
		if (delta < 0)
			value = std::max(value, target);
		else if (delta > 0)
			value = std::min(value, target);
		e->value = value;
	}

	void AXARTPitchEnv(Envelope* e)
	{
		AdvanceEnvelope(e);
	}

	void AXARTVolumeEnv(Envelope* e)
	{
		AdvanceEnvelope(e);
	}

	static sint32 Modulated(const Modulation* m)
	{
		return ToInt((float)(sint32)m->depth * (float)m->lfo.output);
	}

	// a pitch change as a sample rate ratio, from the library's rounded factors
	static float CentsRatio(sint32 cents)
	{
		struct Tables
		{
			std::array<float, 100> cent;
			std::array<float, 12> semitone;
			std::array<float, 128> down; // semitones

			Tables()
			{
				for (size_t i = 0; i < cent.size(); ++i)
					cent[i] = Decimals(std::exp2((double)i / 1200.0), 1000000.0);
				for (size_t i = 0; i < semitone.size(); ++i)
					semitone[i] = Decimals(std::exp2((double)i / 12.0), 1000000.0);
				for (size_t i = 0; i < down.size(); ++i)
					down[i] = Decimals(std::exp2(-(double)i / 12.0), 1000000.0);
			}
		};
		static const Tables s_tables;

		const auto& cent = s_tables.cent;
		if (cents == 0)
			return 1.0f;
		if (cents > 0)
		{
			const float octaves = std::ldexp(1.0f, std::min(cents / 1200, 11));
			return octaves * s_tables.semitone[cents % 1200 / 100] * cent[cents % 100];
		}
		sint32 semitones = -(cents / 100), rest = cents % 100;
		if (rest != 0)
		{
			semitones++;
			rest += 100;
		}
		return cent[rest] * s_tables.down[std::min(semitones, 127)];
	}

	void export_AXARTCents(PPCInterpreter_t* hCPU)
	{
		const float ratio = CentsRatio((sint32)hCPU->gpr[3]);
		hCPU->fpr[1].fp0 = ratio;
		hCPU->fpr[1].fp1 = ratio;
		osLib_returnFromFunction(hCPU, hCPU->gpr[3]);
	}

	void AXARTLpf(LowPass* lpf, AXVPB* voice)
	{
		if (lpf->changed == 0)
			return;
		lpf->changed = 0;
		static constexpr uint32 s_frequencies[]{16000, 12800, 10240, 8000, 6400, 5120, 4000, 3200, 2560, 2000, 1600, 1280,
			1000, 800, 640, 500, 400, 320, 256, 200, 160, 128, 100, 80};
		const uint32 frequency = s_frequencies[std::min<uint32>(lpf->frequency, std::size(s_frequencies) - 1)];
		// one pole
		const double c = 2.0 - std::cos(frequency * 2.0 * M_PI / 32000.0);
		const uint16 b0 = (uint16)((c - std::sqrt(c * c - 1.0)) * 32768.0);
		const uint16 a0 = 0x7FFF - b0;
		if (lpf->start != 0)
		{
			lpf->start = 0;
			AXPBLPF_t setup{};
			setup.on = _swapEndianU16(1);
			setup.a0 = _swapEndianS16((sint16)a0);
			setup.b0 = _swapEndianS16((sint16)b0);
			AXSetVoiceLpf(voice, &setup);
		}
		else
			AXSetVoiceLpfCoefs(voice, a0, b0);
	}

	// 0..359 degrees, clockwise from the front
	static sint32 Degrees(float radians)
	{
		if (!(radians > 0.0f || radians < 0.0f))
			return 0;
		const float turns = radians / 6.283185f;
		return (sint32)(ToUint(radians > 0.0f ? 360.0f * turns : std::fma(360.0f, turns, 360.0f)) % 360);
	}

	// how much later (32 kHz samples) the ear away from the sound hears it: up quickly, then a sample every few degrees until 90
	static uint32 EarDelay(sint32 degrees)
	{
		if (degrees < 4 || degrees >= 120)
			return 0;
		if (degrees < 25)
			return degrees - 3;
		if (degrees >= 90)
			return 120 - degrees;
		uint32 delay = 22;
		for (sint32 last = 26; degrees > last; last += (sint32)delay - 20)
			++delay;
		return delay;
	}

	void AXART3DSound(Position* p)
	{
		if (p->changed == 0)
			return;
		p->changed = 0;
		const sint32 azimuth = Degrees(p->azimuth), elevation = Degrees(p->elevation);
		sint32 pan;
		if (MIXGetSoundMode() == MixSoundMode::SurroundDPL2)
			pan = std::max({1, std::min({64 + azimuth, 126, 243 - azimuth}), azimuth - 296});
		else
			pan = azimuth < 180 ? std::min(64 + azimuth, 126) : std::max(1, azimuth - 296);
		p->pan = (uint8)pan;
		p->span = (uint8)std::clamp(std::max(167 - azimuth, azimuth - 192), 0, 127);
		// a duller sound from below
		p->srcType = (uint8)(elevation >= 350 || elevation < 190 ? AX_SRC_TYPE_LINEAR
				: elevation < 210 || elevation >= 330			 ? AX_SRC_TYPE_LOWPASS3
				: elevation < 230 || elevation >= 310			 ? AX_SRC_TYPE_LOWPASS2
																 : AX_SRC_TYPE_LOWPASS1);
		p->delayLeft = (uint16)EarDelay(359 - azimuth);
		p->delayRight = (uint16)EarDelay(azimuth);
		p->pitch = (float)p->velocity / s_dopplerScale;
		p->volume = ToInt((float)(-60 * 0x10000) * ((float)p->distance / s_distanceScale));
	}

	void AXARTInitArt3D(Position* p)
	{
		Init(p, Type::Position);
		p->azimuth = 0.0f;
		p->elevation = 0.0f;
		p->distance = 0.0f;
		p->velocity = 0.0f;
		p->changed = 0;
		p->pan = 64;
		p->span = 127;
		p->srcType = AX_SRC_TYPE_LINEAR;
		p->delayLeft = 0;
		p->delayRight = 0;
		p->pitch = 1.0f;
		p->volume = SILENT;
	}

	void AXARTInitArtPanning(Panning* p)
	{
		Init(p, Type::Panning);
		p->pan = 64;
		p->span = 127;
	}

	void AXARTInitArtItd(Itd* itd)
	{
		Init(itd, Type::Itd);
		itd->left = 0;
		itd->right = 0;
	}

	void AXARTInitArtSrctype(SrcType* src)
	{
		Init(src, Type::SrcType);
		src->type8 = AX_SRC_TYPE_LINEAR;
	}

	template<Type TType>
	void InitLevel(Level* level)
	{
		Init(level, TType)->value = 0;
	}

	template<Type TType>
	void InitEnvelope(Envelope* e)
	{
		Init(e, TType);
		e->delta = 0;
		e->target = 0;
		e->value = 0;
	}

	template<Type TType>
	void InitModulation(Modulation* m)
	{
		Init(m, TType)->depth = 0;
		AXARTInitLfo(&m->lfo, s_sine.GetPtr(), WAVE_LENGTH, 0.0f);
	}

	void AXARTInitArtLpf(LowPass* lpf)
	{
		Init(lpf, Type::Lpf);
		lpf->start = 1;
		lpf->frequency = 0;
		lpf->changed = 1;
	}

	template<Type TType>
	void InitSwitch(Switch* s)
	{
		Init(s, TType)->on = 1;
	}

	template<Type TType>
	void InitRemoteLevels(RemoteLevels* levels)
	{
		Init(levels, TType);
		for (auto& value : levels->value)
			value = 0;
	}

	/* sounds */

	// what a sound's articulators add up to
	struct Sum
	{
		float ratio{};
		sint32 cents{};
		sint32 volume{}, aux[AX_AUX_BUS_COUNT]{}, fader{}; // 16.16
		uint32 pan{64}, span{127};
		uint32 srcType{AX_SRC_TYPE_LINEAR};
		uint32 delayLeft{}, delayRight{};
		bool drc{};
		uint16 rmt{};
		sint32 rmtFader[AX_MAX_NUM_BUS]{};
		sint32 rmtAux[AX_MAX_NUM_BUS]{SILENT, SILENT, SILENT, SILENT};
	};

	static void Accumulate(sint32& sum, sint32 value)
	{
		sum = (sint32)((uint32)sum + (uint32)value);
	}

	static sint32 Whole(sint32 fixed)
	{
		return fixed >> 16;
	}

	// advance: the envelopes and LFOs go one audio frame on first
	static Sum SumUp(Sound* sound, bool advance)
	{
		Sum sum;
		sum.ratio = (float)sound->sampleRate / (float)AXGetInputSamplesPerSec();
		for (Articulator* a = sound->articulators.GetPtr(); a; a = a->next.GetPtr())
		{
			const Type type = (Type)(uint32)a->type;
			switch (type)
			{
			case Type::Position:
			{
				auto* p = static_cast<Position*>(a);
				AXART3DSound(p);
				sum.ratio += (float)p->pitch;
				Accumulate(sum.volume, p->volume);
				sum.pan = p->pan;
				sum.span = p->span;
				sum.srcType = p->srcType;
				sum.delayLeft = p->delayLeft;
				sum.delayRight = p->delayRight;
				break;
			}
			case Type::Panning:
				sum.pan = static_cast<Panning*>(a)->pan;
				sum.span = static_cast<Panning*>(a)->span;
				break;
			case Type::Itd:
				sum.delayLeft = static_cast<Itd*>(a)->left;
				sum.delayRight = static_cast<Itd*>(a)->right;
				break;
			case Type::SrcType:
				sum.srcType = static_cast<SrcType*>(a)->type8;
				break;
			case Type::Pitch:
				Accumulate(sum.cents, static_cast<Level*>(a)->value);
				break;
			case Type::Volume:
				Accumulate(sum.volume, static_cast<Level*>(a)->value);
				break;
			case Type::AuxAVolume:
			case Type::AuxBVolume:
			case Type::AuxCVolume:
				Accumulate(sum.aux[(uint32)type - (uint32)Type::AuxAVolume], static_cast<Level*>(a)->value);
				break;
			case Type::PitchEnv:
			case Type::VolumeEnv:
			case Type::AuxAVolumeEnv:
			case Type::AuxBVolumeEnv:
			case Type::AuxCVolumeEnv:
			{
				auto* e = static_cast<Envelope*>(a);
				if (advance)
					AdvanceEnvelope(e);
				Accumulate(type == Type::PitchEnv ? sum.cents : type == Type::VolumeEnv ? sum.volume : sum.aux[(uint32)type - (uint32)Type::AuxAVolumeEnv], e->value);
				break;
			}
			case Type::PitchMod:
			case Type::VolumeMod:
			case Type::AuxAVolumeMod:
			case Type::AuxBVolumeMod:
			case Type::AuxCVolumeMod:
			{
				auto* m = static_cast<Modulation*>(a);
				if (advance)
					AXARTLfo(&m->lfo);
				Accumulate(type == Type::PitchMod ? sum.cents : type == Type::VolumeMod ? sum.volume : sum.aux[(uint32)type - (uint32)Type::AuxAVolumeMod], Modulated(m));
				break;
			}
			case Type::Lpf:
				AXARTLpf(static_cast<LowPass*>(a), sound->voice.GetPtr());
				break;
			case Type::Fader:
				sum.fader = static_cast<Level*>(a)->value;
				break;
			case Type::Rmt:
				sum.rmt = static_cast<Switch*>(a)->on;
				break;
			case Type::RmtFader:
			case Type::RmtAuxVolume:
				for (sint32 i = 0; i < AX_MAX_NUM_BUS; ++i)
					(type == Type::RmtFader ? sum.rmtFader : sum.rmtAux)[i] = static_cast<RemoteLevels*>(a)->value[i];
				break;
			case Type::Drc:
				sum.drc = static_cast<Switch*>(a)->on != 0;
				break;
			default:
				break;
			}
		}
		return sum;
	}

	static void SetSourceOf(AXVPB* voice, const Sum& sum)
	{
		AXSetVoiceSrcType(voice, sum.srcType);
		AXSetVoiceSrcRatio(voice, sum.ratio * CentsRatio(Whole(sum.cents)));
		AXSetVoiceItdTarget(voice, sum.delayLeft, sum.delayRight);
	}

	static void SetRemotesOf(AXVPB* voice, const Sum& sum)
	{
		GetInternalVoice(voice)->reserved148_voiceRmtOn = _swapEndianU16(sum.rmt); // AXSetVoiceRmtOn
		voice->sync = (uint32)voice->sync | AX_SYNCFLAG_VOICEREMOTEON;
		const auto& f = sum.rmtFader;
		const auto& a = sum.rmtAux;
		MIXRmtSetVolumes(voice, 0, Whole(f[0]), Whole(f[1]), Whole(f[2]), Whole(f[3]), Whole(a[0]), Whole(a[1]), Whole(a[2]), Whole(a[3]));
	}

	void AXARTInitSound(Sound* sound, AXVPB* voice, uint32 sampleRate)
	{
		sound->voice = voice; // the links are set by AXARTAddSound
		sound->sampleRate = (float)sampleRate;
		sound->articulators = nullptr;
	}

	void AXARTAddArticulator(Sound* sound, Articulator* articulator)
	{
		articulator->next = sound->articulators;
		sound->articulators = articulator;
	}

	uint32 AXARTRemoveArticulator(Sound* sound, Articulator* articulator)
	{
		MEMPTR<Articulator>* link = &sound->articulators;
		while (Articulator* a = link->GetPtr())
		{
			if (a == articulator)
			{
				*link = a->next;
				return 1;
			}
			link = &a->next;
		}
		return 0;
	}

	// starts the sound's mix and has AXARTServiceSounds look after it
	void AXARTAddSound(Sound* sound)
	{
		AXVPB* voice = sound->voice.GetPtr();
		if (!voice)
			return;
		AXVoiceBegin(voice);
		const Sum sum = SumUp(sound, false);
		SetSourceOf(voice, sum);
		MIXInitInputControl(voice, (uint16)Whole(sum.volume), 0);

		StackAllocator<MixControl> control;
		for (sint32 i = 0; i < AX_AUX_BUS_COUNT; ++i)
			control->aux[i] = (sint16)Whole(sum.aux[i]);
		control->pan = (sint16)sum.pan;
		control->span = (sint16)sum.span;
		control->fader = (sint16)Whole(sum.fader);
		control->lfe = 0;
		MIXInitDeviceControl(voice, AX_DEV_TV, 0, control.GetPointer(), 0);
		if (sum.drc)
			MIXDRCInitVoice(voice, 0, 0, Whole(sum.aux[0]), sum.pan, sum.span, Whole(sum.fader));
		SetRemotesOf(voice, sum);

		coreinit::OSLockMutex(&s_mutex);
		sound->prev = nullptr;
		sound->next = s_sounds;
		if (s_sounds)
			s_sounds->prev = sound;
		s_sounds = sound;
		coreinit::OSUnlockMutex(&s_mutex);
		AXVoiceEnd(voice);
	}

	void AXARTRemoveSound(Sound* sound)
	{
		coreinit::OSLockMutex(&s_mutex);
		Sound* next = sound->next.GetPtr();
		Sound* prev = sound->prev.GetPtr();
		if (sound == s_sounds)
		{
			s_sounds = next;
			prev = nullptr;
		}
		else if (prev)
			prev->next = next;
		if (next)
			next->prev = prev;
		coreinit::OSUnlockMutex(&s_mutex);
		if (sound->voice)
			MIXReleaseChannel(sound->voice.GetPtr());
	}

	void AXARTServiceSound(Sound* sound)
	{
		AXVPB* voice = sound->voice.GetPtr();
		if (!voice)
			return;
		const Sum sum = SumUp(sound, true);
		if (AXVoiceProtection_IsProtectedByCurrentThread(voice))
			return;
		SetSourceOf(voice, sum);
		const sint32 fader = Whole(sum.fader);
		MIXSetInput(voice, (uint16)Whole(sum.volume));
		for (uint32 i = 0; i < AX_AUX_BUS_COUNT; ++i)
			MIXSetDeviceAux(voice, AX_DEV_TV, 0, i, Whole(sum.aux[i]));
		MIXSetPan(voice, sum.pan);
		MIXSetSPan(voice, sum.span);
		MIXSetFader(voice, fader);
		if (sum.drc)
		{
			MIXDRCSetAux(voice, Whole(sum.aux[0]));
			MIXDRCSetPan(voice, sum.pan);
			MIXDRCSetSPan(voice, sum.span);
			MIXDRCSetFader(voice, fader);
		}
		SetRemotesOf(voice, sum);
	}

	void AXARTServiceSounds()
	{
		if (!coreinit::OSTryLockMutex(&s_mutex))
			return;
		for (Sound* sound = s_sounds; sound; sound = sound->next.GetPtr())
			AXARTServiceSound(sound);
		coreinit::OSUnlockMutex(&s_mutex);
	}

	void AXARTSet3DDistanceScale(float scale)
	{
		s_distanceScale = scale;
	}

	void AXARTSet3DDopplerScale(float scale)
	{
		s_dopplerScale = scale;
	}

	void AXARTInit()
	{
		s_sounds = nullptr;
		s_distanceScale = 40.0f;
		s_dopplerScale = 20.0f;
		coreinit::OSInitMutex(&s_mutex);
	}

	void AXARTQuit()
	{
		coreinit::OSLockMutex(&s_mutex);
		for (Sound* sound = s_sounds; sound; sound = sound->next.GetPtr())
		{
			if (sound->voice)
				MIXReleaseChannel(sound->voice.GetPtr());
		}
		s_sounds = nullptr;
		coreinit::OSUnlockMutex(&s_mutex);
	}

	template<bool SNDUSER2>
	static void Register()
	{
#define ART_EXPORT_AS(func, name) cafeExportRegisterFunc(func, SNDUSER2 ? "snduser2" : "snd_user", name, LogType::SoundAPI)
#define ART_EXPORT(name) ART_EXPORT_AS(name, #name)
		ART_EXPORT(AXARTInit);
		ART_EXPORT(AXARTQuit);
		ART_EXPORT(AXARTServiceSounds);
		ART_EXPORT(AXARTServiceSound);
		ART_EXPORT(AXARTInitSound);
		ART_EXPORT(AXARTAddSound);
		ART_EXPORT(AXARTRemoveSound);
		ART_EXPORT(AXARTAddArticulator);
		ART_EXPORT(AXARTRemoveArticulator);
		ART_EXPORT(AXART3DSound);
		ART_EXPORT(AXARTSet3DDistanceScale);
		ART_EXPORT(AXARTSet3DDopplerScale);
		ART_EXPORT(AXARTInitLfo);
		ART_EXPORT(AXARTLfo);
		ART_EXPORT(AXARTLpf);
		ART_EXPORT(AXARTPitchEnv);
		ART_EXPORT(AXARTVolumeEnv);
		osLib_addFunction(SNDUSER2 ? "snduser2" : "snd_user", "AXARTCents", export_AXARTCents);

		ART_EXPORT(AXARTInitArt3D);
		ART_EXPORT(AXARTInitArtPanning);
		ART_EXPORT(AXARTInitArtItd);
		ART_EXPORT(AXARTInitArtSrctype);
		ART_EXPORT(AXARTInitArtLpf);
		ART_EXPORT_AS(InitLevel<Type::Pitch>, "AXARTInitArtPitch");
		ART_EXPORT_AS(InitLevel<Type::Volume>, "AXARTInitArtVolume");
		ART_EXPORT_AS(InitLevel<Type::AuxAVolume>, "AXARTInitArtAuxAVolume");
		ART_EXPORT_AS(InitLevel<Type::AuxBVolume>, "AXARTInitArtAuxBVolume");
		ART_EXPORT_AS(InitLevel<Type::AuxCVolume>, "AXARTInitArtAuxCVolume");
		ART_EXPORT_AS(InitLevel<Type::Fader>, "AXARTInitArtFader");
		ART_EXPORT_AS(InitEnvelope<Type::PitchEnv>, "AXARTInitArtPitchEnv");
		ART_EXPORT_AS(InitEnvelope<Type::VolumeEnv>, "AXARTInitArtVolumeEnv");
		ART_EXPORT_AS(InitEnvelope<Type::AuxAVolumeEnv>, "AXARTInitArtAuxAVolumeEnv");
		ART_EXPORT_AS(InitEnvelope<Type::AuxBVolumeEnv>, "AXARTInitArtAuxBVolumeEnv");
		ART_EXPORT_AS(InitEnvelope<Type::AuxCVolumeEnv>, "AXARTInitArtAuxCVolumeEnv");
		ART_EXPORT_AS(InitModulation<Type::PitchMod>, "AXARTInitArtPitchMod");
		ART_EXPORT_AS(InitModulation<Type::VolumeMod>, "AXARTInitArtVolumeMod");
		ART_EXPORT_AS(InitModulation<Type::AuxAVolumeMod>, "AXARTInitArtAuxAVolumeMod");
		ART_EXPORT_AS(InitModulation<Type::AuxBVolumeMod>, "AXARTInitArtAuxBVolumeMod");
		ART_EXPORT_AS(InitModulation<Type::AuxCVolumeMod>, "AXARTInitArtAuxCVolumeMod");
		ART_EXPORT_AS(InitSwitch<Type::Rmt>, "AXARTInitArtRmt");
		ART_EXPORT_AS(InitRemoteLevels<Type::RmtFader>, "AXARTInitArtRmtFader");
		ART_EXPORT_AS(InitRemoteLevels<Type::RmtAuxVolume>, "AXARTInitArtRmtAuxVolume");
		if constexpr (SNDUSER2)
			ART_EXPORT_AS(InitSwitch<Type::Drc>, "AXARTInitArtDRC");
#undef ART_EXPORT
#undef ART_EXPORT_AS
	}
} // namespace snd_user::art

void PS5SoundArticulation_Register()
{
	snd_user::art::Register<false>();
	snd_user::art::Register<true>();
}

// with snd_user or snduser2 (snd_user.cpp): the data they export
void PS5SoundArticulation_Map()
{
	using namespace snd_user::art;
	if (s_mapped++ == 0)
	{
		s_staticData.Allocate();
		MakeWaves();
	}
	s_sounds = nullptr;
	s_distanceScale = 40.0f;
	s_dopplerScale = 20.0f;
	for (const char* library : {"snd_user", "snduser2"})
	{
		osLib_addVirtualPointer(library, "ArticulationMutex", s_mutex.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTSine", s_sine.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTSquare", s_square.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTSaw", s_saw.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTReverseSaw", s_reverseSaw.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTTriangle", s_triangle.GetMPTR());
		osLib_addVirtualPointer(library, "AXARTNoise", s_noise.GetMPTR());
	}
}

void PS5SoundArticulation_Unmap()
{
	using namespace snd_user::art;
	if (s_mapped == 0 || --s_mapped != 0)
		return;
	s_sounds = nullptr;
	s_staticData.Deallocate();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
void PS5SoundArticulation_State(PS5StateStream& s)
{
	using namespace snd_user::art;
	s.Pointer(s_sounds);
	s.Pod(s_distanceScale);
	s.Pod(s_dopplerScale);
}
#endif
