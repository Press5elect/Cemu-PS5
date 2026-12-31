// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes on the console. See RealRemotes.h.
#include "frontend/RealRemotes.h"

#include "diag/bootlog.h"
#include "frontend/BluetoothFirmware.h"
#include "frontend/RealGamePad.h"
#include "input/WiiRemotes.h"

#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <pugixml.hpp>

#include <mutex>

#if defined(__PROSPERO__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

extern "C" int sceKernelOpenEventFlag(intptr_t* flag, const char* name);
extern "C" int sceKernelPollEventFlag(intptr_t flag, uint64_t bits, unsigned int mode, uint64_t* result);
#endif

namespace ps5::frontend
{
	using ps5::bluetooth::Bond;
	using ps5::input::WiiRemotes;

	namespace
	{
		std::mutex s_fileLock; // the thread saves keys, the main thread the setting
		std::vector<Bond> s_bonds;
		bool s_consoleRadio = false;
		bool s_started = false;
#if defined(__PROSPERO__)
		bool s_leftSandbox = false;
#else
		bool s_leftSandbox = true;
#endif

		fs::path File() { return ActiveSettings::GetConfigPath("wiiRemotes.xml"); }

		template<size_t N>
		std::string Hex(const std::array<uint8_t, N>& bytes)
		{
			std::string text;
			for (const uint8_t b : bytes)
				text += fmt::format("{:02x}", b);
			return text;
		}

		template<size_t N>
		bool FromHex(std::string_view text, std::array<uint8_t, N>& bytes)
		{
			if (text.size() != N * 2)
				return false;
			for (size_t i = 0; i < N; ++i)
				if (std::from_chars(text.data() + i * 2, text.data() + i * 2 + 2, bytes[i], 16).ptr != text.data() + i * 2 + 2)
					return false;
			return true;
		}

		void Load()
		{
			pugi::xml_document file;
			if (!file.load_file(File().c_str()))
				return;
			const auto root = file.child("wiiRemotes");
			s_consoleRadio = root.attribute("consoleBluetooth").as_bool();
			for (const auto node : root.children("remote"))
			{
				Bond bond;
				bond.place = node.attribute("place").as_int(1) - 1;
				if (bond.place < 0 || bond.place >= WiiRemotes::kPlaces || s_bonds.size() >= 32 || !FromHex(node.attribute("address").value(), bond.remote) ||
					!FromHex(node.attribute("host").value(), bond.host) || !FromHex(node.attribute("key").value(), bond.key))
					continue;
				s_bonds.push_back(bond);
			}
		}

		void Store() // with the lock
		{
			pugi::xml_document file;
			auto root = file.append_child("wiiRemotes");
			root.append_attribute("consoleBluetooth").set_value(s_consoleRadio);
			for (const Bond& bond : s_bonds)
			{
				auto node = root.append_child("remote");
				node.append_attribute("place").set_value(bond.place + 1);
				node.append_attribute("address").set_value(Hex(bond.remote).c_str());
				node.append_attribute("host").set_value(Hex(bond.host).c_str());
				node.append_attribute("key").set_value(Hex(bond.key).c_str());
			}
			// another file first: a console switched off meanwhile must not leave half of one
			const fs::path path = File();
			fs::path fresh = path;
			fresh += ".new";
			std::error_code ec;
			bool written = file.save_file(fresh.c_str());
			if (written)
				fs::rename(fresh, path, ec);
			written = written && !ec;
			ps5::bootlog::Line("wii remotes: %zu paired, the console's Bluetooth %s: %s", s_bonds.size(), s_consoleRadio ? "allowed" : "not used",
							   written ? "saved" : "could NOT be saved");
		}

		// Other programs that take the console's Bluetooth have a page at this port (WhateverPad and those made from it).
		const char* OtherProgram()
		{
#if defined(__PROSPERO__)
			const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
			if (fd < 0)
				return nullptr;
			struct sockaddr_in to{};
			to.sin_family = AF_INET;
			to.sin_port = htons(8095);
			to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			const bool there = ::connect(fd, reinterpret_cast<const struct sockaddr*>(&to), sizeof(to)) == 0;
			::close(fd);
			return there ? "another program for Bluetooth controllers (port 8095)" : nullptr;
#else
			return nullptr;
#endif
		}
	}

	void SetRealRemotesSandbox(bool left) { s_leftSandbox = left; }

	void StartRealRemotes()
	{
		if (s_started)
			return;
		s_started = true;
		ps5::usb::SetHooks([](const char* line) { ps5::bootlog::Line("%s", line); }, [](const char* name) { SetThreadName(name); });
		WiiRemotes::Options options;
		{
			std::scoped_lock lock(s_fileLock);
			Load();
			options.bonds = s_bonds;
			options.consoleRadio = s_consoleRadio;
		}
		options.save = [](const std::vector<Bond>& bonds) {
			std::scoped_lock lock(s_fileLock);
			s_bonds = bonds;
			Store();
		};
		options.other = OtherProgram;
		options.firmware = BluetoothFirmware;
		StartRealGamePad(s_leftSandbox);
		if (!s_leftSandbox)
			ps5::bootlog::Line("wii remotes: not looked for: the title is in its sandbox, where no USB device can be opened (the lines \"sandbox:\" say why)");
		else
			WiiRemotes::Instance().Start(ps5::usb::SystemBus(), std::move(options));
	}

	void StopRealRemotes()
	{
		if (!s_started)
			return;
		StopRealGamePad();
		(void)WiiRemotes::Instance().Stop(1500);
		StopBluetoothFirmware();
	}

	void AllowConsoleRadio(bool allow)
	{
		{
			std::scoped_lock lock(s_fileLock);
			if (s_consoleRadio == allow)
				return;
			s_consoleRadio = allow;
			Store();
		}
		WiiRemotes::Instance().AllowConsoleRadio(allow);
	}

	void RealRemotesView(ps5::ui::RealRemotes& remotes)
	{
		using Radio = ps5::ui::RealRemotes::Radio;
		using ps5::input::RadioState;
		const auto info = WiiRemotes::Instance().Info();
		remotes.sandboxed = !s_leftSandbox;
		remotes.adapter = info.adapter;
		remotes.bar = info.bar;
		{
			std::scoped_lock lock(s_fileLock);
			remotes.consoleRadio = s_consoleRadio;
		}
		switch (info.state)
		{
		case RadioState::NoAccess: remotes.radio = Radio::NoAccess; break;
		case RadioState::BarMode: remotes.radio = Radio::BarMode; break;
		case RadioState::Unsure: remotes.radio = Radio::Unsure; break;
		case RadioState::NeedsFirmware: remotes.radio = Radio::NeedsFirmware; break;
		case RadioState::FirmwareComing: remotes.radio = Radio::FirmwareComing; break;
		case RadioState::FirmwareMissing: remotes.radio = Radio::FirmwareMissing; break;
		case RadioState::Busy: remotes.radio = Radio::Busy; break;
		case RadioState::Failed: remotes.radio = Radio::Failed; break;
		case RadioState::Starting: remotes.radio = Radio::Starting; break;
		case RadioState::Ready: remotes.radio = Radio::Ready; break;
		case RadioState::Resting: remotes.radio = Radio::Resting; break;
		default: remotes.radio = Radio::NoAdapter; break;
		}
		remotes.result = static_cast<ps5::ui::RealRemotes::Result>(info.search);
		remotes.secondsLeft = info.searchLeft;
		remotes.place = info.searchPlace;
		for (int i = 0; i < WiiRemotes::kPlaces; ++i)
		{
			remotes.places[i].connected = info.connected[i];
			remotes.places[i].paired = info.paired[i];
		}
	}

	void RealRemotesPower()
	{
#if defined(__PROSPERO__)
		// The system's own event flag: its low 16 bits are 1000 while the console works, 300 on the way to rest mode.
		static intptr_t flag = 0;
		static int opened = 1;
		static bool paused = false;
		if (opened == 1 && (opened = sceKernelOpenEventFlag(&flag, "SceSystemStateMgrInfo")) != 0)
			ps5::bootlog::Line("wii remotes: the console's power state cannot be read (0x%08x)", static_cast<unsigned>(opened));
		if (opened != 0)
			return;
		uint64_t bits = 0;
		if (sceKernelPollEventFlag(flag, ~0ull, 2, &bits) != 0)
			return;
		const bool works = (bits & 0xFFFF) == 1000;
		if (works == !paused)
			return;
		paused = !works;
		ps5::bootlog::Line("wii remotes: the console %s", paused ? "goes to rest mode" : "is back from rest mode");
		RealGamePadRests(paused);
		if (paused)
			WiiRemotes::Instance().Pause(700);
		else
			WiiRemotes::Instance().Resume();
#endif
	}

	static_assert(static_cast<int>(ps5::ui::RealRemotes::Result::Full) == static_cast<int>(ps5::bluetooth::RemoteHost::Progress::Full) &&
				  static_cast<int>(ps5::ui::RealRemotes::Result::Connected) == static_cast<int>(ps5::bluetooth::RemoteHost::Progress::Connected));
}
