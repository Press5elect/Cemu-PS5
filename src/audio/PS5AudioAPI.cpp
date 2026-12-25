// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's audio output on the console's AudioOut. See PS5AudioAPI.h.

#include "PS5AudioAPI.h"

#include "platform/ps5/audio/AudioStream.h"
#include "util/helpers/helpers.h"

#include <array>
#include <chrono>

extern "C"
{
	// libSceAudioOut; no SDK header declares these.
	int sceAudioOutInit(void);
	int sceAudioOutOpen(int user, int port, int index, uint32_t frames, uint32_t rate, uint32_t format);
	int sceAudioOutSetVolume(int handle, int channels, const int* volumes);
	int sceAudioOutOutput(int handle, const void* frames);
	int sceAudioOutClose(int handle);
}

namespace ps5::bootlog
{
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
}

// The first controller's user, for the DualSense speaker (frontend/GameSession.cpp; -1: none)
int CemuPS5_PadUserId(int slot);

// The kinds of port and the formats go by the numbers the PlayStation 4's have (OpenOrbis' audio_out.h; the speaker's:
// shadPS4's audioout.h), which the PS5 kept.
struct PS5AudioAPI::Output
{
	const wchar_t* id;
	const wchar_t* name;
	const char* logName;
	int port;
	uint32 channels;	 // that the port takes: 16-bit samples of one or of two
	uint32 format;
	bool ofAController; // opened for the first controller's user, else for the system
};

const PS5AudioAPI::Output PS5AudioAPI::kOutputs[2] = {
	{kDefaultDeviceId, L"Default Device", "audio output", 0, 2, 1, false},
	{kPadSpeakerId, L"DualSense Speaker", "DualSense speaker", 4, 1, 0, true},
};

namespace
{
	constexpr uint32 kSampleRate = 48000; // the console's; Cemu's streams have it too
	constexpr uint32 kFramesAtOnce = 256;
	constexpr int kSystemUser = 0xff;
	constexpr int kNoUser = -1;

	uint64 NowMs()
	{
		return static_cast<uint64>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}
}

bool PS5AudioAPI::InitializeStatic()
{
	static const bool started = [] {
		constexpr auto kStartedBefore = static_cast<int>(0x8026000e);
		const int result = sceAudioOutInit();
		const bool ok = result >= 0 || result == kStartedBefore;
		ps5::bootlog::Line("audio: AudioOut %s (%#x)", ok ? "ready" : "did NOT start", static_cast<unsigned>(result));
		return ok;
	}();
	return started;
}

std::vector<IAudioAPI::DeviceDescriptionPtr> PS5AudioAPI::GetDevices()
{
	std::vector<DeviceDescriptionPtr> devices;
	for (const Output& output : kOutputs)
		devices.emplace_back(std::make_shared<Device>(output.name, output.id));
	return devices;
}

PS5AudioAPI::PS5AudioAPI(const std::wstring& device, uint32 samplerate, uint32 channels, uint32 samples_per_block, uint32 bits_per_sample)
	: IAudioAPI(samplerate, channels, samples_per_block, bits_per_sample), m_output(kOutputs[device == kPadSpeakerId])
{
	if (samplerate != kSampleRate || bits_per_sample != 16)
		throw std::runtime_error(fmt::format("AudioOut: a {} Hz {}-bit stream is not supported", samplerate, bits_per_sample));

	const int user = m_output.ofAController ? CemuPS5_PadUserId(0) : kSystemUser;
	if (user != kNoUser)
		m_port = sceAudioOutOpen(user, m_output.port, 0, kFramesAtOnce, kSampleRate, m_output.format);
	if (m_port < 0)
	{
		ps5::bootlog::Line("audio: the %s could NOT be opened (%#x)", m_output.logName, static_cast<unsigned>(m_port));
		throw std::runtime_error(fmt::format("AudioOut: the port did not open ({:#x})", static_cast<uint32>(m_port)));
	}
	// The port at full volume, a bit for each of its channels: Cemu's volume is applied to the samples.
	constexpr int kFull = 1 << 15;
	std::array<int, 8> volumes;
	volumes.fill(kFull);
	sceAudioOutSetVolume(m_port, (1 << m_output.channels) - 1, volumes.data());

	m_stream = std::make_unique<ps5::audio::AudioStream>(channels, samples_per_block, kBlockCount, m_output.channels);
	m_stream->SetDelayBlocks(GetAudioDelay());
	m_openedAt = NowMs();
	ps5::bootlog::Line("audio: %s open: %u Hz, %u channel(s) in, %u out, latency %u block(s) (%u ms), grain %u frames", m_output.logName, samplerate,
					   channels, m_output.channels, GetAudioDelay(), GetAudioDelay() * samples_per_block * 1000 / samplerate, kFramesAtOnce);
	m_player = std::thread([this] { Play(m_port); });
}

PS5AudioAPI::~PS5AudioAPI()
{
	m_closing = true;
	m_player.join();
	sceAudioOutOutput(m_port, nullptr); // returns once the last frames have been played
	sceAudioOutClose(m_port);

	const ps5::audio::StreamStats st = m_stream->Stats();
	const double seconds = (NowMs() - m_openedAt) / 1000.0;
	ps5::bootlog::Line("audio: %s closed after %.0f s: %llu blocks, %llu underrun(s) (%llu frames of silence), %llu dropped, %llu frames trimmed, "
					   "most queued %.1f ms, %llu grains paused",
					   m_output.logName, seconds, (unsigned long long)st.blocks, (unsigned long long)st.underruns, (unsigned long long)st.silentFrames,
					   (unsigned long long)st.dropped, (unsigned long long)st.trimmedFrames, st.maxQueuedFrames * 1000.0 / m_samplerate,
					   (unsigned long long)st.pausedGrains);
}

bool PS5AudioAPI::NeedAdditionalBlocks() const
{
	m_stream->SetDelayBlocks(GetAudioDelay()); // Audio > Latency can change while the game runs
	return m_stream->NeedMore();
}

size_t PS5AudioAPI::QueuedFrames() const
{
	return m_stream->QueuedFrames();
}

uint32 PS5AudioAPI::DelayBlocks() const
{
	return m_stream->DelayBlocks();
}

bool PS5AudioAPI::FeedBlock(sint16* data)
{
	return m_stream->Push(data);
}

bool PS5AudioAPI::Play()
{
	m_playing = true;
	m_stream->SetPlaying(true);
	return true;
}

bool PS5AudioAPI::Stop()
{
	m_playing = false;
	m_stream->SetPlaying(false);
	return true;
}

void PS5AudioAPI::SetVolume(sint32 volume)
{
	IAudioAPI::SetVolume(volume);
	m_stream->SetVolume(volume);
}

void PS5AudioAPI::SetPaused(bool paused)
{
	m_stream->SetPaused(paused);
}

// The player thread: sceAudioOutOutput returns when the console has taken the frames, which keeps the time.
void PS5AudioAPI::Play(int port)
{
	SetThreadName(m_output.ofAController ? "PS5AudioPad" : "PS5AudioTV");
	constexpr uint64 kReportEveryMs = 60000;
	uint64 reportAt = NowMs() + kReportEveryMs, underrunsReported = 0;
	std::array<sint16, kFramesAtOnce * 2> frames{};
	while (!m_closing.load(std::memory_order::relaxed))
	{
		m_stream->Pull(frames.data(), kFramesAtOnce);
		if (sceAudioOutOutput(port, frames.data()) < 0)
		{
			ps5::bootlog::Line("audio: output failed; the %s stays silent", m_output.logName);
			return;
		}
		if (NowMs() < reportAt)
			continue;
		// at most one line a minute, and only when there is something to tell
		if (const uint64 underruns = m_stream->Stats().underruns; underruns != underrunsReported)
		{
			ps5::bootlog::Line("audio: %llu underrun(s) in the last minute (the guest was slower than real time)", (unsigned long long)(underruns - underrunsReported));
			underrunsReported = underruns;
		}
		reportAt = NowMs() + kReportEveryMs;
	}
}
