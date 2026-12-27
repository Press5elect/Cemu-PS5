// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's microphone on the console's AudioIn. See PS5MicrophoneAPI.h.

#include "PS5MicrophoneAPI.h"

#include "util/helpers/helpers.h"

#include <array>
#include <chrono>
#include <cmath>

extern "C"
{
	// libSceAudioIn; no SDK header declares these (ps5/stubs/audio_in_link_stub.c).
	int sceAudioInOpen(int user, uint32_t kind, uint32_t index, uint32_t samples, uint32_t rate, uint32_t format);
	int sceAudioInInput(int handle, void* samples); // returns once the samples are in
	int sceAudioInClose(int handle);
}

namespace ps5::bootlog
{
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
}

// The first controller's user (ui/PadHubPS5.cpp; -1: none)
int CemuPS5_PadUserId(int slot);

namespace
{
	constexpr uint32 kConsoleRate = 16000, kSamplesAtOnce = ps5::audio::MicrophoneStream::kBlock;
	constexpr uint32 kSigned16Mono = 0;
	// The kinds of input, in the order they are asked for: voice chat (the one that opened the DualSense's microphone in
	// my other titles), general, voice recognition.
	constexpr uint32 kKinds[] = {0, 1, 5};
	constexpr uint32 kReportEvery = kConsoleRate * 10; // samples between two lines about the level

	void Wait(int ms)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	}
}

PS5MicrophoneAPI::PS5MicrophoneAPI(uint32 samplerate, uint32 channels, uint32 samples_per_block, uint32 bits_per_sample)
	: IAudioInputAPI(samplerate, channels, samples_per_block, bits_per_sample)
{
	if (samplerate != 2 * kConsoleRate || channels != 1 || bits_per_sample != 16)
		throw std::runtime_error(fmt::format("AudioIn: {} Hz, {} channel(s), {}-bit is not supported", samplerate, channels, bits_per_sample));
	m_listener = std::thread([this] { Listen(); });
}

PS5MicrophoneAPI::~PS5MicrophoneAPI()
{
	m_closing = true;
	m_listener.join();
}

bool PS5MicrophoneAPI::ConsumeBlock(sint16* data)
{
	m_stream.Pull(data, m_samplesPerBlock);
	return true;
}

bool PS5MicrophoneAPI::Play()
{
	m_wanted = true;
	return true;
}

bool PS5MicrophoneAPI::Stop()
{
	m_wanted = false;
	return true;
}

void PS5MicrophoneAPI::Listen()
{
	SetThreadName("PS5Microphone");
	alignas(64) std::array<sint16, kSamplesAtOnce> samples{};
	int handle = -1, refusals = 0, loudest = 0;
	uint32 heard = 0;
	double squares = 0.0;
	auto close = [&] {
		if (handle >= 0)
			sceAudioInClose(handle);
		handle = -1;
		m_stream.Clear();
	};
	while (!m_closing)
	{
		if (!m_wanted)
		{
			if (handle >= 0)
			{
				ps5::bootlog::Line("microphone: closed, %llu hole(s)", (unsigned long long)m_stream.Holes());
				close();
			}
			refusals = 0;
			Wait(20);
			continue;
		}
		if (handle < 0)
		{
			const int user = CemuPS5_PadUserId(0);
			int answer = -1;
			for (const uint32 kind : kKinds)
			{
				if (user < 0)
					break;
				answer = sceAudioInOpen(user, kind, 0, kSamplesAtOnce, kConsoleRate, kSigned16Mono);
				if (answer >= 0 || refusals == 0)
					ps5::bootlog::Line("microphone: the game listens; input %u %s (%#x)", kind, answer >= 0 ? "open" : "NOT open", static_cast<unsigned>(answer));
				if (answer >= 0)
					break;
			}
			if (answer < 0)
			{
				// the game hears silence; asked again every second (every tenth of one until the closing is asked for)
				++refusals;
				for (int i = 0; i < 10 && m_wanted && !m_closing; ++i)
					Wait(100);
				continue;
			}
			handle = answer;
			heard = 0, loudest = 0, squares = 0.0;
		}
		if (const int result = sceAudioInInput(handle, samples.data()); result < 0)
		{
			ps5::bootlog::Line("microphone: no sound came (%#x); opened again", static_cast<unsigned>(result));
			close();
			Wait(200);
			continue;
		}
		m_stream.Push(samples.data(), samples.size());
		for (const sint16 s : samples)
		{
			loudest = std::max(loudest, std::abs(static_cast<int>(s)));
			squares += static_cast<double>(s) * s;
		}
		heard += kSamplesAtOnce;
		if (heard >= kReportEvery)
		{
			ps5::bootlog::Line("microphone: 10 s heard, loudest %d, average %.0f of 32767", loudest, std::sqrt(squares / heard));
			heard = 0, loudest = 0, squares = 0.0;
		}
	}
	close();
}
