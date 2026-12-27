// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's microphone: the first controller's (the DualSense's own, or its headset's), through the
// console's AudioIn. It is open only while a game has the GamePad's microphone open (MICOpen to MICClose).
#pragma once

#include "IAudioInputAPI.h"

#include "platform/ps5/audio/MicrophoneStream.h"

#include <atomic>
#include <thread>

class PS5MicrophoneAPI : public IAudioInputAPI
{
public:
	class Device : public DeviceDescription
	{
	public:
		Device() : DeviceDescription(L"DualSense Microphone") {}
		std::wstring GetIdentifier() const override { return kDeviceId; }
	};

	static constexpr const wchar_t* kDeviceId = L"pad_microphone";

	PS5MicrophoneAPI(uint32 samplerate, uint32 channels, uint32 samples_per_block, uint32 bits_per_sample);
	~PS5MicrophoneAPI() override;

	AudioInputAPI GetType() const override { return PS5AudioIn; }
	bool ConsumeBlock(sint16* data) override;
	// Both are called for every 3 ms of sound (mic_updateOnAXFrame), so they only say what is wanted.
	bool Play() override;
	bool Stop() override;
	bool IsPlaying() const override { return m_wanted; }

private:
	void Listen();

	ps5::audio::MicrophoneStream m_stream;
	std::atomic<bool> m_wanted{false}, m_closing{false};
	std::thread m_listener;
};
