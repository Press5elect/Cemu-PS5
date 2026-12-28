// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a USB Bluetooth adapter's firmware. See BluetoothFirmware.h.
#include "frontend/BluetoothFirmware.h"

#include "diag/bootlog.h"
#include "frontend/HttpFetch.h"

#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <openssl/evp.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		using ps5::bluetooth::realtek::Chip;
		using ps5::bluetooth::realtek::File;
		using Answer = ps5::input::WiiRemotes::FirmwareAnswer;
		using Clock = std::chrono::steady_clock;

		std::mutex s_firmwareLock;
		std::thread s_fetcher;
		std::atomic<bool> s_fetching{false}, s_endFetch{false};
		bool s_failed = false;
		Clock::time_point s_nextFetch{};

		fs::path Folder() { return ActiveSettings::GetUserDataPath("bluetooth"); }

		bool IsIt(const File& file, const std::vector<uint8_t>& bytes)
		{
			uint8_t hash[EVP_MAX_MD_SIZE];
			unsigned length = 0;
			if (bytes.size() != file.size || EVP_Digest(bytes.data(), bytes.size(), hash, &length, EVP_sha256(), nullptr) != 1)
				return false;
			std::string text;
			for (unsigned i = 0; i < length; ++i)
				text += fmt::format("{:02x}", hash[i]);
			return text == file.sha256;
		}

		bool Read(const File& file, std::vector<uint8_t>& bytes)
		{
			std::ifstream in(Folder() / file.name, std::ios::binary);
			bytes.resize(file.size + 1); // one more shows a file that is too long
			in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			bytes.resize(static_cast<size_t>(in.gcount()));
			return IsIt(file, bytes);
		}

		bool Fetch(const File& file, bool again)
		{
			std::vector<uint8_t> bytes;
			if (Read(file, bytes))
				return true;
			// linux-firmware itself, then a copy of it: the same bytes, or they are not taken
			const std::string places[] = {
				fmt::format("https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtl_bt/{}?id={}", file.name, file.commit),
				fmt::format("https://raw.githubusercontent.com/endlessm/linux-firmware/master/rtl_bt/{}", file.name),
			};
			for (const std::string& place : places)
			{
				if (s_endFetch)
					return false;
				std::string why;
				bytes.clear();
				const bool came = HttpFetch(place, bytes, why, nullptr, &s_endFetch);
				if (!came || !IsIt(file, bytes))
				{
					if (!again) // it is tried every half minute
						ps5::bootlog::Line("bluetooth: %s: %s", place.c_str(), came ? "not the file that is expected" : why.c_str());
					continue;
				}
				std::error_code ec;
				fs::create_directories(Folder(), ec);
				const fs::path path = Folder() / file.name;
				fs::path fresh = path;
				fresh += ".new";
				std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
				out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				out.close();
				if (out)
					fs::rename(fresh, path, ec);
				const bool kept = out && !ec;
				ps5::bootlog::Line("bluetooth: %s fetched (%zu bytes): %s", file.name, bytes.size(), kept ? "kept for the next time" : "could NOT be saved");
				return kept;
			}
			return false;
		}
	}

	Answer BluetoothFirmware(const Chip& chip, std::vector<uint8_t>& firmware, std::vector<uint8_t>& configuration)
	{
		std::scoped_lock lock(s_firmwareLock);
		if (s_fetching)
			return s_failed ? Answer::Missing : Answer::Coming; // a try after one that failed: the page keeps saying so
		if (s_fetcher.joinable())
			s_fetcher.join(); // it is over
		if (Read(chip.firmware, firmware) && Read(chip.configuration, configuration))
		{
			s_failed = false;
			return Answer::Here;
		}
		if (s_endFetch || Clock::now() < s_nextFetch)
			return Answer::Missing;
		s_fetching = true;
		s_fetcher = std::thread([&chip, again = s_failed] {
			SetThreadName("BtFirmware");
			const bool all = Fetch(chip.firmware, again) && Fetch(chip.configuration, again);
			std::scoped_lock done(s_firmwareLock);
			s_failed = !all;
			s_nextFetch = Clock::now() + std::chrono::seconds(30);
			s_fetching = false;
		});
		return s_failed ? Answer::Missing : Answer::Coming;
	}

	void StopBluetoothFirmware()
	{
		s_endFetch = true;
		std::thread fetcher;
		{
			std::scoped_lock lock(s_firmwareLock);
			fetcher = std::move(s_fetcher);
		}
		if (fetcher.joinable())
			fetcher.join();
	}
}
