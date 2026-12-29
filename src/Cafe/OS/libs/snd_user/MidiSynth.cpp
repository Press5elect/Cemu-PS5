// Cemu-PS5: snd_user's and snduser2's MIDI synthesizer and sequencer (SYN, SEQ). Own code.
//
// A title hands SYNInitSynth a wave table bank and SEQAddSequence a standard MIDI file. The synthesizer turns MIDI events into AX voices,
// whose volume, pan and pitch it moves on once per audio frame of 3 ms; the sequencer reads the file's tracks and feeds the synthesizer.
// Both keep their state in memory of the title's, in the layout that titles were built with.
//
// Copyright (C) 2026 Press5elect
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/OS/libs/coreinit/coreinit_MEM.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Cafe/SaveState/StateStream.h"

namespace snd_core
{
	bool AXIsInit();
	sint32 AXGetInputSamplesPerFrame();
	sint32 AXGetInputSamplesPerSec();
} // namespace snd_core

namespace snd_user::midi
{
	using snd_core::AXVPB;

	constexpr uint32 kChannels = 16;
	constexpr uint32 kNotes = 128;
	constexpr uint32 kDrumChannel = 9;
	constexpr uint32 kMidiQueue = 256; // events a synthesizer can keep between two audio frames
	constexpr uint32 kMaxTracks = 64;

	// volumes are tenths of a decibel, pitches cents, both with 16 bits after the point
	constexpr sint32 kSilence = -960 * 0x10000;
	constexpr sint32 kInaudible = -720 * 0x10000; // where a voice is given back
	constexpr uint32 kNoTime = 0x80000000; // a time of zero, in time cents

	enum MidiController : uint32
	{
		CC_MODULATION = 1,
		CC_DATA_ENTRY = 6,
		CC_VOLUME = 7,
		CC_PAN = 10,
		CC_EXPRESSION = 11,
		CC_DATA_ENTRY_FINE = 38,
		CC_HOLD = 64,
		CC_AUX_A = 91,
		CC_AUX_B = 92,
		CC_NRPN_FINE = 98,
		CC_NRPN = 99,
		CC_RPN_FINE = 100,
		CC_RPN = 101,
		CC_SOUND_OFF = 120,
		CC_RESET = 121,
		CC_LOCAL = 122,
		CC_NOTES_OFF = 123, // to 127
	};

	// The bank

	struct WaveBank
	{
		uint32be drums; // offsets from the bank's start
		uint32be programs;
		uint32be regions;
		uint32be articulations;
		uint32be samples;
		uint32be adpcm;
	};

	struct WaveRegion
	{
		uint8 rootKey;
		uint8 keyGroup; // a new note of a group ends the group's last one
		sint16be tune; // cents
		sint32be volume;
		uint32be loopStart; // samples
		uint32be loopLength;
		uint32be articulation;
		uint32be sample;
	};
	static_assert(sizeof(WaveRegion) == 24);

	struct WaveArticulation
	{
		// the LFO, then what it does to volume and pitch by itself and with the modulation wheel all the way up
		sint32be lfoStep;
		sint32be lfoDelay; // audio frames
		sint32be lfoVolume;
		sint32be lfoPitch;
		sint32be lfoVolumeWheel;
		sint32be lfoPitchWheel;
		// envelopes: times in time cents, how much they follow the velocity (attack) and the key (decay), the level held and the release's step
		uint32be volumeAttack;
		uint32be volumeDecay;
		sint32be volumeSustain;
		sint32be volumeRelease;
		uint32be volumeAttackVelocity;
		uint32be volumeDecayKey;
		uint32be pitchAttack;
		uint32be pitchDecay;
		sint32be pitchSustain;
		sint32be pitchRelease;
		uint32be pitchAttackVelocity;
		uint32be pitchDecayKey;
		sint32be pitchPeak;
		uint8 pad[3];
		uint8 drumPan;
	};
	static_assert(sizeof(WaveArticulation) == 80);

	enum class WaveFormat : uint16
	{
		ADPCM = 0,
		PCM16 = 1,
		PCM8 = 2,
	};

	struct WaveSample
	{
		uint16be format;
		uint16be rate;
		uint32be offset; // in units of the format
		uint32be length; // samples
		uint16be adpcm;
		uint16be pad;
	};
	static_assert(sizeof(WaveSample) == 16);

	struct WaveAdpcm
	{
		snd_core::AXPBADPCM_t start;
		snd_core::AXPBADPCMLOOP_t loop;
	};
	static_assert(sizeof(WaveAdpcm) == 46);

	// The synthesizer

	struct Voice;

	struct Synth
	{
		MEMPTR<Synth> next;
		MEMPTR<uint16be> drums;
		MEMPTR<uint16be> programs;
		MEMPTR<WaveRegion> regions;
		MEMPTR<WaveArticulation> articulations;
		MEMPTR<WaveSample> samples;
		MEMPTR<WaveAdpcm> adpcm;
		uint32be sampleData;
		uint32be priorityAlloc;
		uint32be priorityNoteOn;
		uint32be priorityRelease;
		MEMPTR<uint16be> program[kChannels]; // the region of each key
		sint32be masterVolume;
		sint32be drcMasterVolume;
		uint32be mixerSelect;
		uint8 controller[kChannels][128];
		uint8 rpnSelected[kChannels];
		uint8 pad[32];
		sint32be bendRange[kChannels];
		sint32be bend[kChannels];
		sint32be volume[kChannels];
		sint32be expression[kChannels];
		sint32be auxA[kChannels];
		sint32be auxB[kChannels];
		uint8 midi[kMidiQueue][3];
		MEMPTR<uint8> midiEnd;
		uint32be midiCount;
		uint32be activeNotes;
		MEMPTR<Voice> keyGroup[kChannels][16];
		MEMPTR<Voice> note[kChannels][kNotes];
		uint32be initCallback;
		uint32be updateCallback;
	};
	static_assert(offsetof(Synth, masterVolume) == 108 && offsetof(Synth, bendRange) == 2216 && offsetof(Synth, midi) == 2600);
	static_assert(offsetof(Synth, activeNotes) == 3376 && offsetof(Synth, note) == 4404 && sizeof(Synth) == 12604);

	enum EnvelopeState : uint32
	{
		ATTACK = 0,
		DECAY = 1,
		SUSTAIN = 2,
		RELEASE = 3,
		ENDED = 4,
	};

	struct Voice // one for each AX voice, by its index
	{
		uint32be ukn00;
		MEMPTR<AXVPB> vpb;
		MEMPTR<Synth> synth; // null: the voice isn't a synthesizer's
		uint8 channel;
		uint8 key;
		uint8 velocity;
		uint8 pan;
		uint8 keyGroup;
		uint8 pad11[3];
		MEMPTR<WaveRegion> region;
		MEMPTR<WaveArticulation> articulation;
		MEMPTR<WaveSample> sample;
		MEMPTR<WaveAdpcm> adpcm;
		uint32be held; // released while the pedal is down
		uint32be loops;
		float32be rateRatio;
		sint32be cents;
		sint32be volume;
		sint32be lfoPhase;
		sint32be lfoVolume;
		sint32be lfoPitch;
		sint32be lfoStep;
		sint32be lfoDelay;
		sint32be lfoDepth[2]; // volume, pitch
		sint32be lfoDepthWheel[2];
		uint32be volumeState;
		sint32be volumeLevel;
		sint32be volumeAttackPos;
		sint32be volumeAttackStep;
		sint32be volumeDecayStep;
		sint32be volumeSustain;
		sint32be volumeReleaseStep;
		uint32be pitchState;
		sint32be pitchLevel;
		sint32be pitchAttackStep;
		sint32be pitchDecayStep;
		sint32be pitchSustain;
		sint32be pitchReleaseStep;
		sint32be pitchPeak;
	};
	static_assert(offsetof(Voice, volumeState) == 92 && sizeof(Voice) == 148);

	// The sequencer

	enum SeqState : uint32
	{
		SEQ_STOPPED = 0,
		SEQ_RUNNING = 1,
		SEQ_LOOPING = 2,
		SEQ_PAUSED = 3,
	};

	struct Sequence;

	struct Track
	{
		MEMPTR<Sequence> sequence;
		MEMPTR<uint8> start;
		MEMPTR<uint8> end;
		MEMPTR<uint8> pos;
		uint8 status; // the running status
		uint8 pad[3];
		float32be beatsPerSecond;
		uint32be ticksPerFrameAtStart; // 16 bits after the point, as the next two
		uint32be ticksPerFrame;
		uint32be ticksToEvent;
		uint32be running;
	};
	static_assert(sizeof(Track) == 40);

	struct Sequence
	{
		MEMPTR<Sequence> next;
		uint32be state;
		uint16be trackCount;
		sint16be division; // ticks per quarter note
		uint32be tracksRunning;
		uint32be ended;
		Synth synth;
		uint32be controllerCallback[128];
		Track track[kMaxTracks];
	};
	static_assert(offsetof(Sequence, controllerCallback) == 12624 && offsetof(Sequence, track) == 13136);

	struct MixControl
	{
		sint16be aux[3];
		sint16be pan;
		sint16be span;
		sint16be fader;
		sint16be lfe;
		sint16be pad;
	};

	// What the library itself keeps
	struct GuestData
	{
		coreinit::OSMutex synthMutex;
		uint8 pad[4];
		coreinit::OSMutex seqMutex;
		uint8 pad2[4];
		Voice voices[snd_core::AX_MAX_VOICES];
		MixControl control;
		snd_core::AXPBOFFSET_t offsets;
		snd_core::AXPBSRC_t src;
		snd_core::AXPBADPCM_t adpcm;
		uint8 event[4];
	};

	struct Tables
	{
		float part[128]; // of 128
		float sine[64];
		sint32 volume[128]; // of a MIDI value
		sint32 attack[100]; // of a position in the attack
		float semitone[12];
		float cent[100];
		float semitoneDown[97];

		static float Rounded(double value, double digits)
		{
			return (float)(std::round(value * digits) / digits);
		}

		Tables()
		{
			for (int i = 0; i < 128; i++)
			{
				part[i] = Rounded(i / 128.0, 1e6);
				volume[i] = i ? (sint32)(400.0 * std::log10(i / 127.0) * 65536.0) : kSilence;
			}
			for (int i = 0; i < 64; i++)
				sine[i] = Rounded(std::sin(i * M_PI / 32.0), 1e5);
			for (int i = 0; i < 100; i++)
			{
				attack[i] = i ? (sint32)(200.0 * std::log10(i / 99.0) * 65536.0) : kSilence;
				cent[i] = Rounded(std::exp2(i / 1200.0), 1e6);
			}
			for (int i = 0; i < 12; i++)
				semitone[i] = Rounded(std::exp2(i / 12.0), 1e6);
			for (int i = 0; i < 97; i++)
				semitoneDown[i] = Rounded(std::exp2(i / -12.0), 1e6);
		}
	};
	const Tables s_tables;

	// a float as the PowerPC makes an integer of it: towards zero, and the ends of the range for what is outside
	sint32 ToS32(float value)
	{
		if (value >= 2147483648.0f)
			return INT32_MAX;
		return value > -2147483648.0f ? (sint32)value : INT32_MIN;
	}

	uint32 ToU32(float value)
	{
		return value < 2147483648.0f ? (uint32)ToS32(value) : (uint32)ToS32(value - 2147483648.0f) + 0x80000000u;
	}

	float MulAdd(sint32 factor, float part, sint32 value)
	{
		return (float)((double)(float)factor * (double)part + (double)(float)value);
	}

	// SND2: snduser2, which goes with sndcore2 and its sample rates; snd_user knows 32 kHz only
	template<bool SND2>
	struct Library
	{
		static constexpr const char* kName = SND2 ? "snduser2" : "snd_user";
		static constexpr const char* kCoreName = SND2 ? "sndcore2" : "snd_core";

		static inline MEMPTR<GuestData> s_data;
		static inline bool s_synthReady, s_seqReady;
		static inline MEMPTR<Voice> s_voices;
		static inline MEMPTR<Synth> s_synths;
		static inline MEMPTR<Sequence> s_sequences;

		// The library's other parts and AX, by the name a title would call them by
		struct Calls
		{
			HLECALL AXAcquireVoice, AXSetVoicePriority, AXSetVoiceMixerSelect, AXGetDefaultMixerSelect;
			HLECALL MIXAssignChannel, MIXReleaseChannel, MIXInitInputControl, MIXInitDeviceControl, MIXDRCInit;
			HLECALL MIXSetInput, MIXSetAuxA, MIXSetAuxB, MIXSetFader, MIXSetPan, MIXDRCSetFader, MIXDRCSetAux;
		};
		static inline Calls s_calls;
		static inline bool s_callsReady;

		static HLECALL Find(const char* library, const char* name)
		{
			const sint32 index = osLib_getFunctionIndex(library, name);
			HLECALL call = index >= 0 ? PPCInterpreter_getHLECall(index) : nullptr;
			if (!call)
				cemuLog_log(LogType::Force, "{}: the MIDI synthesizer needs {}.{}, which is missing", kName, library, name);
			return call;
		}

		static const Calls& GetCalls()
		{
			if (s_callsReady)
				return s_calls;
			Calls& c = s_calls;
			c.AXAcquireVoice = Find(kCoreName, "AXAcquireVoice");
			c.AXSetVoicePriority = Find(kCoreName, "AXSetVoicePriority");
			c.AXSetVoiceMixerSelect = Find(kCoreName, "AXSetVoiceMixerSelect");
			c.AXGetDefaultMixerSelect = Find(kCoreName, "AXGetDefaultMixerSelect");
			c.MIXAssignChannel = Find(kName, "MIXAssignChannel");
			c.MIXReleaseChannel = Find(kName, "MIXReleaseChannel");
			c.MIXInitInputControl = Find(kName, "MIXInitInputControl");
			c.MIXInitDeviceControl = Find(kName, "MIXInitDeviceControl");
			c.MIXDRCInit = Find(kName, SND2 ? "MIXDRCInitVoice" : "MIXDRCInitChannel");
			c.MIXSetInput = Find(kName, "MIXSetInput");
			c.MIXSetAuxA = Find(kName, "MIXSetAuxA");
			c.MIXSetAuxB = Find(kName, "MIXSetAuxB");
			c.MIXSetFader = Find(kName, "MIXSetFader");
			c.MIXSetPan = Find(kName, "MIXSetPan");
			c.MIXDRCSetFader = Find(kName, "MIXDRCSetFader");
			c.MIXDRCSetAux = Find(kName, "MIXDRCSetAux");
			s_callsReady = true;
			return c;
		}

		// A library function called as the title would, on the title's thread
		template<typename... TArgs>
		static uint32 Call(HLECALL function, TArgs... args)
		{
			static_assert(sizeof...(TArgs) <= 8);
			if (!function)
				return 0;
			PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
			uint32 saved[10];
			std::copy_n(hCPU->gpr + 3, 10, saved);
			const uint32 instructionPointer = hCPU->instructionPointer;
			uint32* gpr = hCPU->gpr + 3;
			((*gpr++ = (uint32)args), ...);
			function(hCPU);
			hCPU = PPCInterpreter_getCurrentInstance(); // the thread may have waited, and gone on on another core
			const uint32 result = hCPU->gpr[3];
			std::copy_n(saved, 10, hCPU->gpr + 3);
			hCPU->instructionPointer = instructionPointer;
			return result;
		}

		static uint32 Address(const void* pointer)
		{
			return memory_getVirtualOffsetFromPointer(const_cast<void*>(pointer));
		}

		static void Lock(coreinit::OSMutex& mutex)
		{
			coreinit::OSLockMutex(&mutex);
		}

		static void Unlock(coreinit::OSMutex& mutex)
		{
			coreinit::OSUnlockMutex(&mutex);
		}

		static sint32 SamplesPerSecond()
		{
			return SND2 ? snd_core::AXGetInputSamplesPerSec() : 32000;
		}

		static sint32 SamplesPerFrame()
		{
			return SND2 ? snd_core::AXGetInputSamplesPerFrame() : 96;
		}

		// ---- envelopes and the LFO

		// a time in audio frames: time cents, and how many more of them for how much of a key or velocity
		static sint32 Frames(uint32 time, uint32 scale, uint8 by)
		{
			if (time == kNoTime)
				return 0;
			const float cents = scale == kNoTime ? (float)(sint32)time : MulAdd((sint32)scale, s_tables.part[by & 0x7F], (sint32)time);
			const float unit = scale == kNoTime ? 78643200.0f : 78642000.0f;
			return ToS32((float)std::exp2((double)(cents / unit)) * 1000.0f) / 3;
		}

		static void StartVolumeEnvelope(Voice* voice)
		{
			const WaveArticulation* art = voice->articulation;
			if (art->volumeAttack == kNoTime)
			{
				voice->volumeLevel = 0;
				voice->volumeState = DECAY;
				if (art->volumeDecay == kNoTime)
				{
					voice->volumeState = SUSTAIN;
					voice->volumeLevel = art->volumeSustain;
					voice->volumeSustain = art->volumeSustain;
					voice->volumeReleaseStep = art->volumeRelease;
					return;
				}
			}
			else
			{
				const sint32 frames = Frames(art->volumeAttack, art->volumeAttackVelocity, voice->velocity);
				voice->volumeState = ATTACK;
				voice->volumeAttackPos = 0;
				voice->volumeAttackStep = frames ? (100 << 16) / frames : (100 << 16);
				voice->volumeLevel = kSilence;
			}
			const sint32 frames = Frames(art->volumeDecay, art->volumeDecayKey, voice->key);
			voice->volumeDecayStep = frames ? kSilence / frames : kSilence;
			voice->volumeSustain = art->volumeSustain;
			voice->volumeReleaseStep = art->volumeRelease;
		}

		static void StepVolumeEnvelope(Voice* voice)
		{
			switch (voice->volumeState)
			{
			case ATTACK:
			{
				const sint32 pos = (sint32)((uint32)voice->volumeAttackPos + (uint32)voice->volumeAttackStep);
				voice->volumeAttackPos = pos;
				const sint32 level = pos < (99 << 16) ? s_tables.attack[std::max(pos >> 16, 0)] : 0;
				voice->volumeLevel = level;
				if (level == 0)
					voice->volumeState = DECAY;
				break;
			}
			case DECAY:
			{
				sint32 level = voice->volumeLevel + voice->volumeDecayStep;
				if (level <= voice->volumeSustain)
				{
					level = voice->volumeSustain;
					voice->volumeState = SUSTAIN;
				}
				voice->volumeLevel = level;
				if (level <= kInaudible)
				{
					voice->volumeState = ENDED;
					voice->synth->note[voice->channel & 15][voice->key & 127] = nullptr;
				}
				break;
			}
			case RELEASE:
				if (voice->volumeLevel <= kInaudible)
					voice->volumeState = ENDED;
				else
					voice->volumeLevel = voice->volumeLevel + voice->volumeReleaseStep;
				break;
			default:
				break;
			}
		}

		static void StartPitchEnvelope(Voice* voice)
		{
			const WaveArticulation* art = voice->articulation;
			const sint32 peak = art->pitchPeak;
			voice->pitchLevel = 0;
			voice->pitchPeak = peak;
			if (peak == 0)
				return;
			if (art->pitchAttack == kNoTime)
			{
				voice->pitchLevel = peak;
				voice->pitchState = DECAY;
				if (art->pitchDecay == kNoTime)
				{
					voice->pitchState = SUSTAIN;
					voice->pitchLevel = art->pitchSustain;
					voice->pitchSustain = art->pitchSustain;
					voice->pitchReleaseStep = art->pitchRelease;
					return;
				}
			}
			else
			{
				const sint32 frames = Frames(art->pitchAttack, art->pitchAttackVelocity, voice->velocity);
				voice->pitchState = ATTACK;
				voice->pitchAttackStep = frames ? peak / frames : peak;
			}
			const sint32 frames = Frames(art->pitchDecay, art->pitchDecayKey, voice->key);
			voice->pitchDecayStep = -(frames ? peak / frames : peak);
			voice->pitchSustain = art->pitchSustain;
			voice->pitchReleaseStep = art->pitchRelease;
		}

		static void StepPitchEnvelope(Voice* voice)
		{
			const sint32 peak = voice->pitchPeak;
			if (peak == 0)
				return;
			// `up`: the envelope goes up first. What is reached or passed depends on it
			const bool up = peak > 0;
			const auto passed = [](sint32 value, sint32 limit, bool rising) { return rising ? value >= limit : value <= limit; };
			sint32 level = voice->pitchLevel;
			bool over = false;
			switch (voice->pitchState)
			{
			case ATTACK:
				level += voice->pitchAttackStep;
				if (passed(level, peak, up))
				{
					level = peak;
					voice->pitchState = DECAY;
				}
				break;
			case DECAY:
				level += voice->pitchDecayStep;
				if (passed(level, 0, !up))
					over = true;
				else if (passed(level, voice->pitchSustain, !up))
				{
					level = voice->pitchSustain;
					voice->pitchState = SUSTAIN;
				}
				break;
			case RELEASE:
				level += voice->pitchReleaseStep;
				over = passed(level, 0, !up);
				break;
			default:
				return;
			}
			if (over)
			{
				voice->pitchPeak = 0;
				level = 0;
			}
			voice->pitchLevel = level;
		}

		static void StartLfo(Voice* voice)
		{
			const WaveArticulation* art = voice->articulation;
			voice->lfoPhase = 0;
			voice->lfoVolume = 0;
			voice->lfoPitch = 0;
			voice->lfoStep = art->lfoStep;
			voice->lfoDelay = art->lfoDelay;
			voice->lfoDepth[0] = art->lfoVolume;
			voice->lfoDepth[1] = art->lfoPitch;
			voice->lfoDepthWheel[0] = art->lfoVolumeWheel;
			voice->lfoDepthWheel[1] = art->lfoPitchWheel;
		}

		static void StepLfo(Voice* voice)
		{
			if (voice->lfoDelay != 0)
			{
				voice->lfoDelay = voice->lfoDelay - 1;
				return;
			}
			const uint32 phase = (uint32)voice->lfoPhase + (uint32)voice->lfoStep;
			voice->lfoPhase = (sint32)phase;
			const float wave = s_tables.sine[(phase >> 16) & 63];
			const float wheel = s_tables.part[voice->synth->controller[voice->channel & 15][CC_MODULATION] & 0x7F];
			voice->lfoVolume = ToS32(MulAdd(voice->lfoDepthWheel[0], wheel, voice->lfoDepth[0]) * wave);
			voice->lfoPitch = ToS32(MulAdd(voice->lfoDepthWheel[1], wheel, voice->lfoDepth[1]) * wave);
		}

		// ---- voices

		static sint16 InputVolume(const Voice* voice)
		{
			return (sint16)((voice->volume + voice->lfoVolume + voice->volumeLevel) >> 16);
		}

		static sint16 Fader(const Voice* voice, sint32 masterVolume)
		{
			const Synth* synth = voice->synth;
			const uint32 channel = voice->channel & 15;
			return (sint16)((synth->volume[channel] + synth->expression[channel] + masterVolume) >> 16);
		}

		static float PlaybackRatio(const Voice* voice)
		{
			const sint32 cents = (voice->cents + voice->lfoPitch + voice->pitchLevel + voice->synth->bend[voice->channel & 15]) / 0x10000;
			float pitch = 1.0f;
			if (cents > 0)
			{
				const sint32 octave = cents / 1200;
				pitch = std::exp2((float)octave) * s_tables.semitone[cents % 1200 / 100];
				pitch *= s_tables.cent[cents % 100];
			}
			else if (cents < 0)
			{
				// down to the semitone below, and up again by cents
				const sint32 down = (-cents + 99) / 100;
				pitch = s_tables.semitoneDown[std::min(down, 96)] * s_tables.cent[down * 100 + cents];
			}
			return voice->rateRatio * pitch;
		}

		static bool FindWave(Voice* voice)
		{
			const Synth* synth = voice->synth;
			const uint16 index = synth->program[voice->channel & 15][voice->key & 127];
			if (index == 0xFFFF)
				return false;
			WaveRegion* region = synth->regions.GetPtr() + index;
			WaveSample* sample = synth->samples.GetPtr() + region->sample;
			voice->region = region;
			voice->articulation = synth->articulations.GetPtr() + region->articulation;
			voice->sample = sample;
			voice->adpcm = synth->adpcm.GetPtr() + sample->adpcm;
			return true;
		}

		static uint32 AdpcmNibble(uint32 sample)
		{
			return sample / 14 * 16 + sample % 14 + 2;
		}

		static void SetSample(Voice* voice)
		{
			AXVPB* vpb = voice->vpb;
			const WaveRegion* region = voice->region;
			const WaveSample* sample = voice->sample;
			const uint32 loopStart = region->loopStart, loopLength = region->loopLength;
			const uint32 loopEnd = loopStart + loopLength;
			const bool loops = loopEnd != 0;
			const WaveFormat format = (WaveFormat)(uint16)sample->format;
			if (format > WaveFormat::PCM8)
				return;
			const uint32 offset = sample->offset;
			voice->loops = loops ? 1 : 0;
			uint32 loop = offset, end, current = offset;
			uint16 axFormat = snd_core::AX_FORMAT_ADPCM;
			if (format == WaveFormat::ADPCM)
			{
				current = offset + 2; // after the first header
				loop = loops ? offset + AdpcmNibble(loopStart) : current;
				end = offset + AdpcmNibble((loops ? loopEnd : (uint32)sample->length) - 1);
			}
			else
			{
				axFormat = format == WaveFormat::PCM16 ? snd_core::AX_FORMAT_PCM16 : snd_core::AX_FORMAT_PCM8;
				if (loops)
					loop = offset + loopStart;
				end = offset + (loops ? loopEnd : (uint32)sample->length) - 1;
			}
			auto& offsets = s_data->offsets;
			offsets.format = _swapEndianU16(axFormat);
			offsets.loopFlag = _swapEndianU16(loops ? 1 : 0);
			offsets.loopOffset = _swapEndianU32(loop);
			offsets.endOffset = _swapEndianU32(end);
			offsets.currentOffset = _swapEndianU32(current);
			offsets.samples = _swapEndianU32(voice->synth->sampleData);
			snd_core::AXVoiceBegin(vpb);
			snd_core::AXSetVoiceOffsets(vpb, &offsets);
			if (format == WaveFormat::ADPCM)
			{
				snd_core::AXSetVoiceAdpcm(vpb, &voice->adpcm->start);
				if (loops)
					snd_core::AXSetVoiceAdpcmLoop(vpb, &voice->adpcm->loop);
			}
			else
			{
				auto& gain = s_data->adpcm;
				gain = {};
				gain.gain = _swapEndianU16(format == WaveFormat::PCM16 ? 0x800 : 0x100);
				snd_core::AXSetVoiceAdpcm(vpb, &gain);
			}
			snd_core::AXVoiceEnd(vpb);
		}

		static void SetPlaybackRatio(Voice* voice)
		{
			AXVPB* vpb = voice->vpb;
			const uint32 ratio = ToU32(65536.0f * PlaybackRatio(voice));
			auto& src = s_data->src;
			src = {};
			src.ratioHigh = _swapEndianU16((uint16)(ratio >> 16));
			src.ratioLow = _swapEndianU16((uint16)ratio);
			snd_core::AXVoiceBegin(vpb);
			snd_core::AXSetVoiceSrc(vpb, &src);
			snd_core::AXSetVoiceSrcType(vpb, snd_core::AX_SRC_TYPE_LINEAR);
			snd_core::AXVoiceEnd(vpb);
		}

		static void ReleaseNote(Voice* voice, uint32 priority)
		{
			voice->volumeState = RELEASE;
			voice->pitchState = RELEASE;
			Call(GetCalls().AXSetVoicePriority, voice->vpb.GetMPTR(), priority);
		}

		static void ForgetVoice(Voice* voice)
		{
			Synth* synth = voice->synth;
			if (voice->keyGroup)
				synth->keyGroup[voice->channel & 15][voice->keyGroup & 15] = nullptr;
			auto& note = synth->note[voice->channel & 15][voice->key & 127];
			if (note.GetPtr() == voice)
				note = nullptr;
		}

		static void FreeVoice(AXVPB* vpb)
		{
			Call(GetCalls().MIXReleaseChannel, Address(vpb));
			snd_core::AXFreeVoice(vpb);
		}

		// AX takes a voice away for one of a higher priority
		static void export_VoiceDropped(PPCInterpreter_t* hCPU)
		{
			ppcDefineParamStructPtr(vpb, AXVPB, 0);
			if (s_voices)
			{
				Voice* voice = s_voices.GetPtr() + vpb->index;
				Call(GetCalls().MIXReleaseChannel, Address(vpb));
				if (Synth* synth = voice->synth)
				{
					ForgetVoice(voice);
					voice->synth = nullptr;
					synth->activeNotes = synth->activeNotes - 1;
				}
			}
			osLib_returnFromFunction(PPCInterpreter_getCurrentInstance(), 0);
		}

		static void NoteOff(Synth* synth, uint32 channel, uint32 key)
		{
			auto& note = synth->note[channel][key];
			if (!note)
				return;
			if (synth->controller[channel][CC_HOLD] > 64)
			{
				note->held = 1;
				return;
			}
			ReleaseNote(note, synth->priorityRelease);
			note = nullptr;
		}

		static void NoteOn(Synth* synth, uint32 channel, uint32 key, uint32 velocity)
		{
			if (velocity == 0)
			{
				NoteOff(synth, channel, key);
				return;
			}
			const Calls& calls = GetCalls();
			auto& note = synth->note[channel][key];
			if (note)
			{
				ReleaseNote(note, synth->priorityRelease);
				note = nullptr;
			}
			const uint32 vpbAddress = Call(calls.AXAcquireVoice, (uint32)synth->priorityAlloc, RPLLoader_MakePPCCallable(export_VoiceDropped), Address(synth));
			if (vpbAddress == MPTR_NULL)
				return;
			AXVPB* vpb = (AXVPB*)memory_getPointerFromVirtualOffset(vpbAddress);
			Voice* voice = s_voices.GetPtr() + vpb->index;
			voice->vpb = vpb;
			voice->synth = synth;
			voice->channel = (uint8)channel;
			voice->key = (uint8)key;
			voice->velocity = (uint8)velocity;
			voice->held = 0;
			if (!FindWave(voice))
			{
				voice->synth = nullptr;
				FreeVoice(vpb);
				return;
			}
			note = voice;
			synth->activeNotes = synth->activeNotes + 1;
			voice->keyGroup = voice->region->keyGroup;
			if (voice->keyGroup)
			{
				auto& group = synth->keyGroup[channel][voice->keyGroup & 15];
				if (Voice* last = group)
				{
					last->synth = nullptr;
					FreeVoice(last->vpb);
					synth->note[channel][last->key & 127] = nullptr;
					synth->activeNotes = synth->activeNotes - 1;
				}
				group = voice;
			}
			const WaveRegion* region = voice->region;
			voice->rateRatio = (float)(uint32)voice->sample->rate / (float)SamplesPerSecond();
			voice->cents = (sint32)((uint32)(((sint32)key - region->rootKey) * 100 + region->tune) << 16);
			voice->volume = s_tables.volume[velocity] + region->volume;
			const uint8 channelPan = synth->controller[channel][CC_PAN];
			voice->pan = channel == kDrumChannel ? voice->articulation->drumPan : channelPan;
			StartLfo(voice);
			StartVolumeEnvelope(voice);
			StartPitchEnvelope(voice);

			Call(calls.MIXAssignChannel, vpbAddress);
			Call(calls.MIXInitInputControl, vpbAddress, (sint32)InputVolume(voice), 0);
			const sint32 auxA = synth->auxA[channel] >> 16;
			MixControl& control = s_data->control;
			control = {};
			control.aux[0] = (sint16)auxA;
			control.aux[1] = (sint16)(synth->auxB[channel] >> 16);
			control.aux[2] = -960;
			control.pan = voice->pan;
			control.span = 127;
			control.fader = Fader(voice, synth->masterVolume);
			Call(calls.MIXInitDeviceControl, vpbAddress, 0, 0, Address(&control), 0);
			const sint32 drcFader = Fader(voice, synth->drcMasterVolume);
			if constexpr (SND2)
				Call(calls.MIXDRCInit, vpbAddress, 0, 0, auxA, channelPan, 127, drcFader);
			else
				Call(calls.MIXDRCInit, vpbAddress, 0, auxA, channelPan, drcFader);
			Call(calls.AXSetVoiceMixerSelect, vpbAddress, (uint32)synth->mixerSelect);
			if (synth->initCallback)
				PPCCoreCallback(synth->initCallback, vpb, synth, channel);
			SetSample(voice);
			SetPlaybackRatio(voice);
			snd_core::AXSetVoiceState(vpb, 1);
			Call(calls.AXSetVoicePriority, vpbAddress, (uint32)synth->priorityNoteOn);
		}

		static void RunVoice(Voice* voice)
		{
			Synth* synth = voice->synth;
			if (!synth)
				return;
			AXVPB* vpb = voice->vpb;
			if (!voice->loops && vpb->playbackState == 0) // played to its end
			{
				ForgetVoice(voice);
				voice->volumeState = ENDED;
			}
			StepVolumeEnvelope(voice);
			if (voice->volumeState == ENDED)
			{
				if (voice->keyGroup)
					synth->keyGroup[voice->channel & 15][voice->keyGroup & 15] = nullptr;
				voice->synth = nullptr;
				FreeVoice(vpb);
				synth->activeNotes = synth->activeNotes - 1;
				return;
			}
			StepLfo(voice);
			StepPitchEnvelope(voice);

			const Calls& calls = GetCalls();
			const uint32 vpbAddress = Address(vpb);
			const uint32 channel = voice->channel & 15;
			const sint32 auxA = synth->auxA[channel] >> 16;
			Call(calls.MIXSetInput, vpbAddress, (sint32)InputVolume(voice));
			Call(calls.MIXSetAuxA, vpbAddress, auxA);
			Call(calls.MIXSetAuxB, vpbAddress, synth->auxB[channel] >> 16);
			Call(calls.MIXSetFader, vpbAddress, (sint32)Fader(voice, synth->masterVolume));
			Call(calls.MIXDRCSetFader, vpbAddress, (sint32)Fader(voice, synth->drcMasterVolume));
			Call(calls.MIXDRCSetAux, vpbAddress, auxA);
			if (channel != kDrumChannel)
				Call(calls.MIXSetPan, vpbAddress, (uint32)synth->controller[channel][CC_PAN]);
			if (synth->updateCallback)
				PPCCoreCallback(synth->updateCallback, vpb, synth, channel);
			snd_core::AXSetVoiceSrcRatio(vpb, PlaybackRatio(voice));
		}

		// ---- MIDI events

		static void SetProgram(Synth* synth, uint32 channel, uint32 program)
		{
			synth->program[channel] = (channel == kDrumChannel ? synth->drums : synth->programs).GetPtr() + program * kNotes;
		}

		static void ReleaseAll(Synth* synth, uint32 channel)
		{
			for (auto& note : synth->note[channel])
			{
				if (!note)
					continue;
				ReleaseNote(note, synth->priorityRelease);
				note = nullptr;
			}
		}

		static void ResetControllers(Synth* synth, uint32 channel, uint8 volume, uint8 pan, uint8 expression)
		{
			synth->bendRange[channel] = 200 << 16;
			synth->bend[channel] = 0;
			std::fill_n(synth->controller[channel], 128, (uint8)0);
			SetController(synth, channel, CC_VOLUME, volume);
			SetController(synth, channel, CC_PAN, pan);
			SetController(synth, channel, CC_EXPRESSION, expression);
			SetController(synth, channel, CC_AUX_A, 0);
			SetController(synth, channel, CC_AUX_B, 0);
		}

		static void SetController(Synth* synth, uint32 channel, uint32 number, uint32 value)
		{
			if (number >= 128 || value >= 128)
				return;
			uint8* controller = synth->controller[channel];
			controller[number] = (uint8)value;
			switch (number)
			{
			case CC_DATA_ENTRY:
			case CC_DATA_ENTRY_FINE:
				// the one registered parameter there is: 0, the pitch bend's range
				if (synth->rpnSelected[channel] && controller[CC_RPN] == 0 && controller[CC_RPN_FINE] == 0)
					synth->bendRange[channel] = (controller[CC_DATA_ENTRY] * 100 + controller[CC_DATA_ENTRY_FINE]) << 16;
				break;
			case CC_VOLUME:
				synth->volume[channel] = s_tables.volume[value];
				break;
			case CC_EXPRESSION:
				synth->expression[channel] = s_tables.volume[value];
				break;
			case CC_HOLD:
				if (value < 64)
				{
					for (auto& note : synth->note[channel])
					{
						if (!note || !note->held)
							continue;
						ReleaseNote(note, synth->priorityRelease);
						note = nullptr;
					}
				}
				break;
			case CC_AUX_A:
				synth->auxA[channel] = s_tables.volume[value];
				break;
			case CC_AUX_B:
				synth->auxB[channel] = s_tables.volume[value];
				break;
			case CC_NRPN_FINE:
			case CC_NRPN:
				synth->rpnSelected[channel] = 0;
				break;
			case CC_RPN_FINE:
			case CC_RPN:
				synth->rpnSelected[channel] = 1;
				break;
			case CC_RESET:
				if (value == 0)
					ResetControllers(synth, channel, controller[CC_VOLUME], controller[CC_PAN], controller[CC_EXPRESSION]);
				else
					ResetControllers(synth, channel, 100, 64, 127);
				break;
			default:
				if (number == CC_SOUND_OFF || number >= CC_NOTES_OFF)
					ReleaseAll(synth, channel);
				break;
			}
		}

		static void RunMidi(Synth* synth, const uint8* event)
		{
			const uint32 channel = event[0] & 15;
			const uint32 a = event[1], b = event[2];
			switch (event[0] >> 4)
			{
			case 0x8:
				NoteOff(synth, channel, a & 127);
				break;
			case 0x9:
				snd_core::AXUserBegin();
				NoteOn(synth, channel, a & 127, b & 127);
				snd_core::AXUserEnd();
				break;
			case 0xB:
				SetController(synth, channel, a, b);
				break;
			case 0xC:
				SetProgram(synth, channel, a);
				break;
			case 0xE:
				synth->bend[channel] = ToS32((float)synth->bendRange[channel] * ((float)((sint32)(a + b * 128) - 8192) * (1.0f / 8192.0f)));
				break;
			default:
				break;
			}
		}

		// ---- SYN

		static void InitVoices(MEMPTR<Voice> voices)
		{
			if (!snd_core::AXIsInit() || !voices || s_synthReady)
				return;
			for (sint32 i = 0; i < snd_core::AX_MAX_VOICES; i++)
				voices[i].synth = nullptr;
			s_voices = voices;
			s_synths = nullptr;
			coreinit::OSInitMutex(&s_data->synthMutex);
			s_synthReady = true;
		}

		static void SYNInit()
		{
			InitVoices(s_data->voices);
		}

		static void SYNInitSpecifyMem(Voice* memory)
		{
			InitVoices(memory);
		}

		static void SYNQuit()
		{
			s_synthReady = false;
			s_voices = nullptr;
		}

		static void SYNRunAudioFrame()
		{
			if (!s_synthReady)
				return;
			for (sint32 i = 0; i < snd_core::AX_MAX_VOICES && s_voices; i++)
				RunVoice(s_voices.GetPtr() + i);
			if (!coreinit::OSTryLockMutex(&s_data->synthMutex))
				return;
			for (Synth* synth = s_synths; synth; synth = synth->next)
			{
				const uint32 count = std::min<uint32>(synth->midiCount, kMidiQueue);
				for (uint32 i = 0; i < count; i++)
				{
					RunMidi(synth, synth->midi[i]);
					synth->midiCount = synth->midiCount - 1;
				}
				synth->midiCount = 0;
				synth->midiEnd = synth->midi[0];
			}
			Unlock(s_data->synthMutex);
		}

		static void SYNInitSynth(Synth* synth, WaveBank* bank, uint32 sampleData, uint32 sampleDataEnd, uint32 priorityAlloc, uint32 priorityNoteOn, uint32 priorityRelease)
		{
			uint8* base = (uint8*)bank;
			synth->drums = (uint16be*)(base + bank->drums);
			synth->programs = (uint16be*)(base + bank->programs);
			synth->regions = (WaveRegion*)(base + bank->regions);
			synth->articulations = (WaveArticulation*)(base + bank->articulations);
			synth->samples = (WaveSample*)(base + bank->samples);
			synth->adpcm = (WaveAdpcm*)(base + bank->adpcm);
			synth->sampleData = sampleData;
			synth->priorityAlloc = priorityAlloc;
			synth->priorityNoteOn = priorityNoteOn;
			synth->priorityRelease = priorityRelease;
			synth->masterVolume = 0;
			synth->drcMasterVolume = kSilence;
			synth->mixerSelect = Call(GetCalls().AXGetDefaultMixerSelect);
			for (uint32 channel = 0; channel < kChannels; channel++)
			{
				SetProgram(synth, channel, 0);
				ResetControllers(synth, channel, 100, 64, 127);
				for (auto& group : synth->keyGroup[channel])
					group = nullptr;
				for (auto& note : synth->note[channel])
					note = nullptr;
			}
			std::memset(synth->midi, 0, sizeof(synth->midi));
			synth->midiEnd = synth->midi[0];
			synth->midiCount = 0;
			synth->activeNotes = 0;
			synth->initCallback = MPTR_NULL;
			synth->updateCallback = MPTR_NULL;
			Lock(s_data->synthMutex);
			synth->next = s_synths;
			s_synths = synth;
			Unlock(s_data->synthMutex);
		}

		static void SYNQuitSynth(Synth* synth)
		{
			Lock(s_data->synthMutex);
			if (synth->activeNotes != 0 && s_voices)
			{
				for (sint32 i = 0; i < snd_core::AX_MAX_VOICES; i++)
				{
					Voice* voice = s_voices.GetPtr() + i;
					if (voice->synth.GetPtr() != synth)
						continue;
					FreeVoice(voice->vpb);
					voice->synth = nullptr;
				}
			}
			for (MEMPTR<Synth>* link = &s_synths; *link; link = &(*link)->next)
			{
				if (link->GetPtr() != synth)
					continue;
				*link = synth->next;
				break;
			}
			Unlock(s_data->synthMutex);
		}

		static void SYNMidiInput(Synth* synth, uint8* event)
		{
			Lock(s_data->synthMutex);
			const uint32 count = synth->midiCount;
			if (count < kMidiQueue)
			{
				std::memcpy(synth->midi[count], event, 3);
				synth->midiCount = count + 1;
				synth->midiEnd = synth->midi[0] + (count + 1) * 3;
			}
			else
				cemuLog_logOnce(LogType::Force, "{}: more than {} MIDI events in one audio frame, the rest is left out", kName, kMidiQueue);
			Unlock(s_data->synthMutex);
		}

		static void SYNSetMasterVolume(Synth* synth, sint32 volume)
		{
			synth->masterVolume = (sint32)((uint32)volume << 16);
		}

		static sint32 SYNGetMasterVolume(Synth* synth)
		{
			return synth->masterVolume >> 16;
		}

		static void SYNDRCSetMasterVolume(Synth* synth, sint32 volume)
		{
			synth->drcMasterVolume = (sint32)((uint32)volume << 16);
		}

		static sint32 SYNDRCGetMasterVolume(Synth* synth)
		{
			return synth->drcMasterVolume >> 16;
		}

		static void SYNSetMixerSelect(Synth* synth, uint32 mixerSelect)
		{
			synth->mixerSelect = mixerSelect;
		}

		static uint32 SYNGetMixerSelect(Synth* synth)
		{
			return synth->mixerSelect;
		}

		static uint32 SYNGetActiveNotes(Synth* synth)
		{
			return synth->activeNotes;
		}

		static uint32 SYNGetMidiController(Synth* synth, uint32 channel, uint32 number)
		{
			return synth->controller[channel & 15][number & 127];
		}

		static uint32 ExchangeCallback(uint32be& callback, uint32 function)
		{
			const uint32 last = callback;
			Lock(s_data->synthMutex);
			callback = function;
			Unlock(s_data->synthMutex);
			return last;
		}

		static uint32 SYNSetInitCallback(Synth* synth, uint32 function)
		{
			return ExchangeCallback(synth->initCallback, function);
		}

		static uint32 SYNSetUpdateCallback(Synth* synth, uint32 function)
		{
			return ExchangeCallback(synth->updateCallback, function);
		}

		// ---- SEQ

		static uint32 ReadVariable(Track* track)
		{
			uint8* pos = track->pos;
			uint32 value = 0;
			uint8 byte;
			do
			{
				byte = *pos++;
				value = value << 7 | (byte & 0x7F);
			} while (byte & 0x80);
			track->pos = pos;
			return value;
		}

		static uint32 TicksPerFrame(const Sequence* sequence, float beatsPerSecond)
		{
			const sint32 samples = SamplesPerFrame();
			const float samplesPerBeat = SND2 ? (float)(samples / 3 * 1000) / beatsPerSecond : 32000.0f / beatsPerSecond;
			const float samplesPerTick = samplesPerBeat / (float)(sint32)sequence->division;
			return ToU32((float)samples / samplesPerTick * 65536.0f);
		}

		static void SetTempo(Track* track, float beatsPerSecond)
		{
			track->beatsPerSecond = beatsPerSecond;
			track->ticksPerFrame = TicksPerFrame(track->sequence, beatsPerSecond);
		}

		static void EndTrack(Track* track)
		{
			Sequence* sequence = track->sequence;
			track->running = 0;
			sequence->tracksRunning = sequence->tracksRunning - 1;
			if (sequence->tracksRunning == 0)
				sequence->ended = 1;
		}

		static void RunMetaEvent(Track* track)
		{
			uint8* pos = track->pos;
			const uint8 type = *pos;
			track->pos = pos + 1;
			if (type == 0x2F)
			{
				EndTrack(track);
				return;
			}
			const uint32 length = ReadVariable(track);
			pos = track->pos;
			if (type == 0x51) // microseconds per quarter note
			{
				track->pos = pos + 3;
				SetTempo(track, 1000000.0f / (float)(uint32)(pos[0] << 16 | pos[1] << 8 | pos[2]));
				return;
			}
			track->pos = pos + length;
		}

		static uint32 DataBytes(uint8 status)
		{
			if (status < 0x80)
				return 0;
			if (status >= 0xF0)
				return status == 0xF2 ? 2 : status == 0xF3 ? 1 : 0;
			return (status & 0xE0) == 0xC0 ? 1 : 2;
		}

		static void RunEvent(Sequence* sequence, Track* track)
		{
			uint8* pos = track->pos;
			if (*pos >= 0x80)
			{
				track->status = *pos;
				track->pos = pos + 1;
			}
			const uint8 status = track->status;
			if (status == 0xF0 || status == 0xF7)
			{
				const uint32 length = ReadVariable(track);
				track->pos = track->pos.GetPtr() + length;
			}
			else if (status == 0xFF)
				RunMetaEvent(track);
			else
			{
				uint8 event[3] = {status, 0, 0};
				const uint32 count = DataBytes(status);
				pos = track->pos;
				std::copy_n(pos, count, event + 1);
				track->pos = pos + count;
				if ((status & 0xF0) == 0xB0)
				{
					if (const uint32 callback = sequence->controllerCallback[event[1] & 127])
						PPCCoreCallback(callback, track, (uint32)event[1]);
				}
				SYNMidiInput(&sequence->synth, event);
			}
			if (track->pos.GetMPTR() >= track->end.GetMPTR())
				EndTrack(track);
		}

		static void SEQInit()
		{
			if (s_seqReady)
				return;
			s_sequences = nullptr;
			coreinit::OSInitMutex(&s_data->seqMutex);
			s_seqReady = true;
		}

		static void SEQQuit()
		{
			s_seqReady = false;
			s_sequences = nullptr;
		}

		static void SEQSetState(Sequence* sequence, uint32 state)
		{
			if (state == SEQ_RUNNING || state == SEQ_LOOPING)
			{
				if (sequence->state == SEQ_STOPPED) // from the start; a paused one goes on
				{
					Lock(s_data->seqMutex);
					const uint32 count = sequence->trackCount;
					for (uint32 i = 0; i < std::min(count, kMaxTracks); i++)
					{
						Track* track = sequence->track + i;
						track->pos = track->start;
						track->ticksPerFrame = track->ticksPerFrameAtStart;
						track->ticksToEvent = ReadVariable(track) << 16;
						track->running = 1;
					}
					sequence->tracksRunning = count;
					Unlock(s_data->seqMutex);
				}
				sequence->ended = 0;
			}
			else if (state == SEQ_STOPPED || state == SEQ_PAUSED)
			{
				for (uint32 channel = 0; channel < kChannels; channel++)
				{
					uint8 event[3] = {(uint8)(0xB0 | channel), CC_NOTES_OFF, 0};
					Lock(s_data->seqMutex);
					SYNMidiInput(&sequence->synth, event);
					Unlock(s_data->seqMutex);
				}
			}
			sequence->state = state;
		}

		static void RunTrack(Sequence* sequence, Track* track)
		{
			uint32 ticks = track->ticksPerFrame;
			while (track->ticksToEvent <= ticks)
			{
				ticks -= track->ticksToEvent;
				RunEvent(sequence, track);
				if (!track->running)
					break;
				track->ticksToEvent = ReadVariable(track) << 16;
			}
			track->ticksToEvent = track->ticksToEvent - ticks;
		}

		static void SEQRunAudioFrame()
		{
			if (!s_seqReady || !coreinit::OSTryLockMutex(&s_data->seqMutex))
				return;
			for (Sequence* sequence = s_sequences; sequence; sequence = sequence->next)
			{
				if (sequence->state == SEQ_RUNNING || sequence->state == SEQ_LOOPING)
				{
					for (uint32 i = 0; i < std::min<uint32>(sequence->trackCount, kMaxTracks); i++)
					{
						if (sequence->track[i].running == 1 || sequence->track[i].running == 2)
							RunTrack(sequence, sequence->track + i);
					}
				}
				if (sequence->ended)
				{
					const bool again = sequence->state == SEQ_LOOPING;
					SEQSetState(sequence, SEQ_STOPPED);
					if (again)
						SEQSetState(sequence, SEQ_LOOPING);
				}
			}
			Unlock(s_data->seqMutex);
		}

		// the tracks of a standard MIDI file, at `pos` after its header
		static void ReadTracks(Sequence* sequence, uint8* pos, uint32 count)
		{
			constexpr uint32 kTrackChunk = 0x4D54726B; // "MTrk"
			for (uint32 i = 0; i < count;)
			{
				const uint32 type = *(uint32be*)pos;
				const uint32 length = *(uint32be*)(pos + 4);
				pos += 8;
				if (type == kTrackChunk)
				{
					Track* track = sequence->track + i++;
					track->sequence = sequence;
					track->start = pos;
					track->end = pos + length;
					track->pos = pos;
					track->ticksPerFrameAtStart = TicksPerFrame(sequence, 2.0f); // 120 beats a minute, unless the file says otherwise
					track->running = 0;
				}
				pos += length;
			}
		}

		static void Link(Sequence* sequence)
		{
			Lock(s_data->seqMutex);
			sequence->next = s_sequences;
			s_sequences = sequence;
			Unlock(s_data->seqMutex);
		}

		static void SEQAddSequence(Sequence* sequence, uint8* midi, WaveBank* bank, uint32 sampleData, uint32 sampleDataEnd, uint32 priorityAlloc, uint32 priorityNoteOn, uint32 priorityRelease)
		{
			SYNInitSynth(&sequence->synth, bank, sampleData, sampleDataEnd, priorityAlloc, priorityNoteOn, priorityRelease);
			sequence->state = SEQ_STOPPED;
			for (auto& callback : sequence->controllerCallback)
				callback = MPTR_NULL;
			const uint32 headerLength = *(uint32be*)(midi + 4);
			const uint16 format = *(uint16be*)(midi + 8);
			sequence->trackCount = *(uint16be*)(midi + 10);
			sequence->division = *(sint16be*)(midi + 12);
			if (format == 0)
				sequence->trackCount = 1;
			if (sequence->trackCount > kMaxTracks)
			{
				cemuLog_log(LogType::Force, "{}: a MIDI file with {} tracks, {} are played", kName, (uint32)sequence->trackCount, kMaxTracks);
				sequence->trackCount = kMaxTracks;
			}
			if (format <= 1)
				ReadTracks(sequence, midi + 8 + headerLength, sequence->trackCount);
			sequence->tracksRunning = (uint32)sequence->trackCount;
			Link(sequence);
		}

		static void SEQRemoveSequence(Sequence* sequence)
		{
			Lock(s_data->seqMutex);
			Sequence* it = s_sequences;
			s_sequences = nullptr;
			while (it)
			{
				Sequence* next = it->next;
				if (it != sequence)
					Link(it);
				it = next;
			}
			Unlock(s_data->seqMutex);
			SYNQuitSynth(&sequence->synth);
		}

		static void SEQRegisterControllerCallback(Sequence* sequence, uint32 number, uint32 function)
		{
			sequence->controllerCallback[number & 127] = function;
		}

		static uint32 SEQGetState(Sequence* sequence)
		{
			return sequence->state;
		}

		static void SEQSetTempo(Sequence* sequence, sint32 track, float beatsPerMinute)
		{
			const float beatsPerSecond = beatsPerMinute / 60.0f;
			if (track >= 0 && track < (sint32)kMaxTracks)
				SetTempo(sequence->track + track, beatsPerSecond);
			else if (track == -1)
			{
				for (uint32 i = 0; i < std::min<uint32>(sequence->trackCount, kMaxTracks); i++)
					SetTempo(sequence->track + i, beatsPerSecond);
			}
		}

		// by itself, since the wrapper of the others has no way to return a float
		static void export_SEQGetTempo(PPCInterpreter_t* hCPU)
		{
			ppcDefineParamStructPtr(sequence, Sequence, 0);
			ppcDefineParamU32(track, 1);
			const float beatsPerMinute = track < kMaxTracks ? (float)sequence->track[track].beatsPerSecond * 60.0f : 0.0f;
			hCPU->fpr[1].fp0 = beatsPerMinute;
			hCPU->fpr[1].fp1 = beatsPerMinute;
			hCPU->instructionPointer = hCPU->spr.LR;
		}

		static void SEQSetVolume(Sequence* sequence, sint32 volume)
		{
			SYNSetMasterVolume(&sequence->synth, volume);
		}

		static sint32 SEQGetVolume(Sequence* sequence)
		{
			return SYNGetMasterVolume(&sequence->synth);
		}

		static void SEQDRCSetVolume(Sequence* sequence, sint32 volume)
		{
			SYNDRCSetMasterVolume(&sequence->synth, volume);
		}

		static sint32 SEQDRCGetVolume(Sequence* sequence)
		{
			return SYNDRCGetMasterVolume(&sequence->synth);
		}

		static void SEQSetMixerSelect(Sequence* sequence, uint32 mixerSelect)
		{
			SYNSetMixerSelect(&sequence->synth, mixerSelect);
		}

		static uint32 SEQGetMixerSelect(Sequence* sequence)
		{
			return SYNGetMixerSelect(&sequence->synth);
		}

		static void Register()
		{
			// the memory is Cemu's own and stays; what is in it is the last title's
			if (!s_data)
				s_data = MEMPTR<GuestData>(coreinit_allocFromSysArea(sizeof(GuestData), 32));
			std::memset((void*)s_data.GetPtr(), 0, sizeof(GuestData));
			s_synthReady = s_seqReady = s_callsReady = false;
			s_voices = nullptr;
			s_synths = nullptr;
			s_sequences = nullptr;
			osLib_addVirtualPointer(kName, "SynthMutex", Address(&s_data->synthMutex));
			osLib_addVirtualPointer(kName, "SeqMutex", Address(&s_data->seqMutex));

#define MIDI_EXPORT(name) cafeExportRegisterFunc(Library<SND2>::name, kName, #name, LogType::SoundAPI)
			MIDI_EXPORT(SYNInit);
			MIDI_EXPORT(SYNInitSpecifyMem);
			MIDI_EXPORT(SYNQuit);
			MIDI_EXPORT(SYNRunAudioFrame);
			MIDI_EXPORT(SYNInitSynth);
			MIDI_EXPORT(SYNQuitSynth);
			MIDI_EXPORT(SYNMidiInput);
			MIDI_EXPORT(SYNSetMasterVolume);
			MIDI_EXPORT(SYNGetMasterVolume);
			MIDI_EXPORT(SYNDRCSetMasterVolume);
			MIDI_EXPORT(SYNDRCGetMasterVolume);
			MIDI_EXPORT(SYNSetMixerSelect);
			MIDI_EXPORT(SYNGetMixerSelect);
			MIDI_EXPORT(SYNGetActiveNotes);
			MIDI_EXPORT(SYNGetMidiController);
			MIDI_EXPORT(SYNSetInitCallback);
			MIDI_EXPORT(SYNSetUpdateCallback);
			MIDI_EXPORT(SEQInit);
			MIDI_EXPORT(SEQQuit);
			MIDI_EXPORT(SEQSetState);
			MIDI_EXPORT(SEQGetState);
			MIDI_EXPORT(SEQRunAudioFrame);
			MIDI_EXPORT(SEQAddSequence);
			MIDI_EXPORT(SEQRemoveSequence);
			MIDI_EXPORT(SEQRegisterControllerCallback);
			MIDI_EXPORT(SEQSetTempo);
			osLib_addFunction(kName, "SEQGetTempo", export_SEQGetTempo);
			MIDI_EXPORT(SEQSetVolume);
			MIDI_EXPORT(SEQGetVolume);
			MIDI_EXPORT(SEQDRCSetVolume);
			MIDI_EXPORT(SEQDRCGetVolume);
			MIDI_EXPORT(SEQSetMixerSelect);
			MIDI_EXPORT(SEQGetMixerSelect);
#undef MIDI_EXPORT
		}
	};
} // namespace snd_user::midi

void PS5MidiSynth_Register()
{
	snd_user::midi::Library<false>::Register();
	snd_user::midi::Library<true>::Register();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
template<bool SND2>
static void MidiPS5State(PS5StateStream& s)
{
	using Midi = snd_user::midi::Library<SND2>;
	s.Pod(Midi::s_data);
	s.Pod(Midi::s_synthReady);
	s.Pod(Midi::s_seqReady);
	s.Pod(Midi::s_voices);
	s.Pod(Midi::s_synths);
	s.Pod(Midi::s_sequences);
}

void PS5MidiSynth_State(PS5StateStream& s)
{
	MidiPS5State<false>(s);
	MidiPS5State<true>(s);
}
#endif
