// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's audio output on the console's AudioOut (IAudioAPI::PS5AudioOut).
//
// Cemu's TV and GamePad sound keep their own settings, as on the PC (General settings > Audio: Latency,
// and Device, Channels and Volume for each), and each opens its own device. There are two (kOutputs, PS5AudioAPI.cpp):
// Default Device, the console's audio output, where the console mixes the two; and DualSense Speaker, the
// speaker of the first controller. The GamePad's is Disabled by default, as in Cemu.
//
// Each stream has a thread that hands the console 256 frames at a time and waits as long as they take to play. What
// they are made of (the queue, the mix to the device's channels, the volume, the pause, the counts for the log) is
// platform/ps5/audio/AudioStream.h, which the host test drives.
#pragma once

#include "IAudioAPI.h"

#include <atomic>
#include <memory>
#include <thread>

namespace ps5::audio
{
	class AudioStream;
}

class PS5AudioAPI : public IAudioAPI
{
public:
	class Device : public DeviceDescription
	{
	public:
		Device(const std::wstring& name, std::wstring id) : DeviceDescription(name), m_id(std::move(id)) {}
		std::wstring GetIdentifier() const override { return m_id; }

	private:
		std::wstring m_id;
	};

	static constexpr const wchar_t* kDefaultDeviceId = L"default";
	static constexpr const wchar_t* kPadSpeakerId = L"pad_speaker";

	PS5AudioAPI(const std::wstring& device, uint32 samplerate, uint32 channels, uint32 samples_per_block, uint32 bits_per_sample);
	~PS5AudioAPI() override;

	AudioAPI GetType() const override { return PS5AudioOut; }
	bool NeedAdditionalBlocks() const override;
	bool FeedBlock(sint16* data) override;
	bool Play() override;
	bool Stop() override;
	void SetVolume(sint32 volume) override;
	void SetPaused(bool paused) override;
	size_t QueuedFrames() const; // waiting to be played; these two are for the settings test
	uint32 DelayBlocks() const;	 // the latency the stream holds to

	static bool InitializeStatic();
	static std::vector<DeviceDescriptionPtr> GetDevices();

private:
	struct Output; // one of the devices, for the console
	static const Output kOutputs[2];

	void Play(int port);

	std::unique_ptr<ps5::audio::AudioStream> m_stream;
	const Output& m_output;
	int m_port = -1;
	std::atomic<bool> m_closing{false};
	std::thread m_player;
	uint64 m_openedAt = 0; // steady clock, ms
};
