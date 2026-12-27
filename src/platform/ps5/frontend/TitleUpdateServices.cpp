// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - System Updates' services. See TitleUpdateServices.h.
#include "frontend/TitleUpdateServices.h"
#include "frontend/HttpFetch.h"
#include "frontend/LauncherConfig.h"

#include "diag/bootlog.h"
#include "cemu_ps5_identity.h"

#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		using titleupdate::State;

		std::string s_folder, s_version;
		std::atomic<bool> s_cancel{false}; // for the request under way: a connection that gives nothing ends at once

		std::string ReadText(const std::string& path)
		{
			std::ifstream file(path, std::ios::binary);
			std::stringstream text;
			text << file.rdbuf();
			return text.str();
		}

		void Log(const char* line)
		{
			ps5::bootlog::Line("%s", line);
		}

		int Get(const std::string& url, std::vector<uint8_t>& out, unsigned)
		{
			std::string why;
			HttpAnswer answer;
			if (HttpFetch(url, out, why, nullptr, &s_cancel, &answer))
				return static_cast<int>(answer.status);
			ps5::bootlog::Line("update: %s", why.c_str());
			return answer.status >= 400 ? static_cast<int>(answer.status) : -1;
		}

		int Download(const std::string& url, const std::string& path, uint64_t limit, const std::function<bool(uint64_t, uint64_t)>& progress)
		{
			constexpr size_t kBlock = 1024 * 1024; // the drive gets whole blocks
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if (!file)
				return -1;
			std::vector<char> block;
			block.reserve(kBlock);
			uint64_t done = 0;
			bool large = false;
			const auto flush = [&] {
				file.write(block.data(), static_cast<std::streamsize>(block.size()));
				block.clear();
				return file.good();
			};
			HttpStream stream;
			std::string why;
			long status = 0;
			const bool whole = stream.Get(url, 0, [&](const uint8_t* data, size_t size) {
				done += size;
				large = limit != 0 && done > limit;
				if (large || (progress && !progress(done, 0)))
					return false;
				block.insert(block.end(), data, data + size);
				return block.size() < kBlock || flush();
			}, why, &s_cancel, &status);
			if (large)
				return 413;
			if (!whole)
			{
				if (!s_cancel.load())
					ps5::bootlog::Line("update: %s", why.c_str());
				return status >= 400 ? static_cast<int>(status) : -1;
			}
			const bool written = flush();
			file.close();
			return written && !file.fail() ? static_cast<int>(status) : -1;
		}

		class Services final : public ps5::ui::ISystemUpdates
		{
		public:
			std::string Version() override { return titleupdate::VersionLabel(s_version, CEMU_PS5_IS_RELEASE != 0); }
			titleupdate::State State() override { return titleupdate::GetState(); }
			titleupdate::Status Status() override { return titleupdate::GetStatus(); }
			void Check() override
			{
				m_automatic = Automatic::Ended;
				Begin();
				titleupdate::Check();
			}
			void Download() override
			{
				Begin();
				titleupdate::Download();
			}
			void Reinstall() override
			{
				Begin();
				titleupdate::Reinstall();
			}
			void Cancel() override
			{
				titleupdate::Cancel(); // first: what ends the request is then known as the player's wish
				s_cancel.store(true);
			}
			bool Install() override { return titleupdate::Install(); }

			std::vector<updates::NoteLine> NewerNotes() override { return updates::FromNotes(titleupdate::GetStatus().notes); }
			std::vector<updates::NoteLine> Changes() override
			{
				int versions = 0;
				return updates::Changes(ReadText(s_folder + "/CHANGELOG.md"), "", s_version, &versions);
			}
			std::vector<updates::NoteLine> ChangesSinceLastStart() override
			{
				const std::string seen = SeenVersion();
				const titleupdate::Version before = titleupdate::ParseVersion(seen), now = titleupdate::ParseVersion(s_version);
				if (!now.valid || (before.valid && titleupdate::CompareVersions(before, now) == 0))
					return {};
				SetSeenVersion(titleupdate::ToString(now));
				if (!before.valid || titleupdate::CompareVersions(before, now) > 0)
					return {};
				ps5::bootlog::Line("update: the first start of v%s after v%s: What's New", titleupdate::ToString(now).c_str(), seen.c_str());
				int versions = 0;
				return updates::Changes(ReadText(s_folder + "/CHANGELOG.md"), seen, s_version, &versions);
			}

			// Once a start; two more tries, 20 s apart, for a network that is not up yet.
			bool AutomaticCheck(std::string& notice) override
			{
				const auto now = std::chrono::steady_clock::now();
				if (m_automatic == Automatic::Ended || s_folder.empty())
					return false;
				if (m_automatic == Automatic::Pending)
				{
					if (now < m_nextTry)
						return false;
					m_automatic = Automatic::Running;
					Begin();
					titleupdate::Check();
					return false;
				}
				const titleupdate::State state = titleupdate::GetState();
				if (state == titleupdate::State::Checking)
					return false;
				if (state == titleupdate::State::Failed && ++m_tries < 3)
				{
					m_automatic = Automatic::Pending;
					m_nextTry = now + std::chrono::seconds(20);
					return false;
				}
				m_automatic = Automatic::Ended;
				if (state != titleupdate::State::Available)
					return false;
				notice = "Cemu PS5 v" + titleupdate::GetStatus().version + " is available. Open System Updates to install it.";
				return true;
			}

		private:
			static void Begin()
			{
				const titleupdate::State state = titleupdate::GetState();
				if (state != titleupdate::State::Checking && state != titleupdate::State::Downloading && state != titleupdate::State::Verifying)
					s_cancel.store(false);
			}

			enum class Automatic : uint8_t { Pending, Running, Ended } m_automatic = Automatic::Pending;
			int m_tries = 0;
			std::chrono::steady_clock::time_point m_nextTry{};
		};
	}

	void RecoverTitleUpdate(const char* titleFolder)
	{
		(void)titleupdate::Recover(titleFolder, Log);
	}

	void StartTitleUpdates(const char* titleFolder, const char* version)
	{
		if (!s_folder.empty())
			return; // the launcher is back from a game
		s_folder = titleFolder;
		s_version = version;
		titleupdate::Setup setup;
		setup.app_dir = s_folder;
		setup.version = s_version;
		setup.release = CEMU_PS5_IS_RELEASE != 0;
		setup.http_get = Get;
		setup.http_download = Download;
		setup.log = Log;
		std::istringstream files(ReadText(s_folder + "/resources/files.txt"));
		for (std::string line; std::getline(files, line);)
			if (!line.empty())
				setup.shipped.push_back(line);
		titleupdate::Init(setup);
	}

	ps5::ui::ISystemUpdates& TitleUpdates()
	{
		static Services services;
		return services;
	}

	void StopTitleUpdates()
	{
		if (s_folder.empty())
			return;
		titleupdate::Cancel();
		s_cancel.store(true);
		// as the other downloads: a name lookup without a network can take long, and gets three seconds
		const auto runs = [] {
			const State state = titleupdate::GetState();
			return state == State::Checking || state == State::Downloading;
		};
		for (int i = 0; i < 300 && runs(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (!runs())
			titleupdate::Stop();
	}
}
