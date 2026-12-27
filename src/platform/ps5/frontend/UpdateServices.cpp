// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's update from Nintendo's servers. See UpdateServices.h.
#include "frontend/UpdateServices.h"

#include "diag/bootlog.h"
#include "frontend/HttpFetch.h"
#include "storage/DataFolder.h"
#include "storage/WriteHelper.h"
#include "updates/Package.h"
#include "vfs/CemuVfs.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/TitleList/TitleInfo.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "config/ActiveSettings.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		using Stage = ps5::ui::UpdateStatus::Stage;

#if defined(CEMU_GUEST_TEST_HOST)
		// ps5/tests/titles/run-update-test.py's own server and certificates
		std::string Server() { return std::getenv("CEMU_TEST_UPDATE_SERVER"); }
		ps5::updates::KeyHash Authority()
		{
			ps5::updates::KeyHash hash;
			for (size_t i = 0; i < hash.size(); ++i)
				hash[i] = static_cast<uint8_t>(std::stoi(std::string(std::getenv("CEMU_TEST_UPDATE_CA")).substr(i * 2, 2), nullptr, 16));
			return hash;
		}
#else
		std::string Server() { return "http://ccs.cdn.wup.shop.nintendo.net/ccs/download/"; } // as Cemu's NintendoURLs::CCSURL
		const ps5::updates::KeyHash& Authority() { return ps5::updates::kNintendoCa; }
#endif
		constexpr uint32_t kUpdateType = 0x0005000e;

		struct Work
		{
			std::mutex mutex;
			std::thread thread;
			ps5::ui::UpdateStatus status; // under mutex
			ps5::updates::Progress progress;
			std::atomic<int> answer{-1}; // -1 none yet, 0 no, 1 yes
			std::atomic<bool> ended{true};
		};
		Work& W()
		{
			static Work* const work = new Work; // the process ends without destructors
			return *work;
		}

		void Set(Stage stage, const std::string& message = {})
		{
			std::lock_guard lock(W().mutex);
			W().status.stage = stage;
			W().status.message = message;
		}

		bool Whole(HttpStream& http, const std::string& url, std::vector<uint8_t>& out, std::string& why, long& status)
		{
			out.clear();
			return http.Get(url, 0, [&out](const uint8_t* data, size_t size) {
				out.insert(out.end(), data, data + size);
				return out.size() < (16u << 20);
			}, why, &W().progress.cancel, &status);
		}

		// The new one in the old one's place; the old one stays if that fails.
		bool Swap(const fs::path& made, const fs::path& place, const fs::path& aside, std::string& why)
		{
			std::error_code ec;
			fs::create_directories(place.parent_path(), ec);
			const bool had = fs::exists(place, ec);
			if (had)
			{
				fs::rename(place, aside, ec);
				if (ec)
				{
					why = ec.message();
					return false;
				}
			}
			fs::rename(made, place, ec);
			if (!ec)
				return true;
			why = ec.message();
			if (had)
				fs::rename(aside, place, ec);
			return false;
		}

		void Run(const uint64_t updateId, const fs::path mlc)
		{
			Work& w = W();
			const auto cancelled = [&w] { return w.progress.cancel.load(); };
			const std::string url = Server() + fmt::format("{:016x}/", updateId);
			HttpStream http;
			std::vector<uint8_t> data;
			std::string why;
			long status = 0;
			if (!Whole(http, url + "tmd", data, why, status))
			{
				if (cancelled())
					return Set(Stage::Finished, "Cancelled.");
				ps5::bootlog::Line("update: %016llx: %s", static_cast<unsigned long long>(updateId), why.c_str());
				if (status == 404)
					return Set(Stage::Finished, "There is no update for this game.");
				return Set(Stage::Failed, "Failed to connect to server");
			}
			ps5::updates::Package package;
			if (!ps5::updates::ReadPackage(data, Authority(), package, why) || package.titleId != updateId)
			{
				ps5::bootlog::Line("update: %016llx: %zu bytes: %s", static_cast<unsigned long long>(updateId), data.size(), why.empty() ? "another title's" : why.c_str());
				return Set(Stage::Failed, "The server's answer can't be used: " + (why.empty() ? std::string("it is another title's") : why) + ".");
			}
			uint16 installed = 0;
			const bool has = CafeTitleList::HasTitle(updateId, installed);
			ps5::bootlog::Line("update: %016llx: v%u, %zu contents, %.1f MB; installed: %s", static_cast<unsigned long long>(updateId), package.version, package.contents.size(),
							   double(package.Bytes()) / 1e6, has ? fmt::format("v{}", installed).c_str() : "none");
			if (has && installed >= package.version)
				return Set(Stage::Finished, fmt::format("The newest update (v{}) is installed already.", installed));
			{
				std::lock_guard lock(w.mutex);
				w.status.version = package.version;
				w.status.installed = has;
				w.status.installedVersion = installed;
				w.status.total = package.Bytes();
				w.status.stage = Stage::Question;
			}
			while (w.answer.load() < 0 && !cancelled())
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			if (w.answer.load() != 1)
				return Set(Stage::Finished, "Cancelled.");
			w.progress.done.store(0);
			w.progress.total.store(package.Bytes());
			Set(Stage::Downloading);

			// the ticket: the key its files are encrypted with
			NCrypto::ETicketParser ticket;
			if (!Whole(http, url + "cetk", data, why, status))
			{
				ps5::bootlog::Line("update: its ticket: %s", why.c_str());
				return cancelled() ? Set(Stage::Finished, "Cancelled.") : Set(Stage::Failed, "Failed to connect to server");
			}
			if (!ticket.parse(data.data(), data.size()) || ticket.GetTitleId() != updateId || ticket.IsPersonalized())
			{
				ps5::bootlog::Line("update: its ticket can't be used (%zu bytes)", data.size());
				return Set(Stage::Failed, "The update's ticket can't be used.");
			}
			NCrypto::AesKey key;
			ticket.GetTitleKey(key);
			std::array<uint8_t, 16> titleKey;
			std::memcpy(titleKey.data(), key.b, 16);

			// Outside usr/title, so that no scan finds half an update.
			const fs::path work = mlc / "usr/update_download", made = work / "new", aside = work / "old";
			std::error_code ec;
			fs::remove_all(work, ec);
			fs::create_directories(made, ec);
			ps5::updates::Io io;
			io.fetch = [&](const std::string& name, uint64_t from, const ps5::updates::Sink& sink, std::string& reason) {
				const bool ok = http.Get(url + name, from, sink, reason, &w.progress.cancel);
				if (!ok && !cancelled())
					ps5::bootlog::Line("update: %s broke off (asked for from %llu): %s", name.c_str(), static_cast<unsigned long long>(from), reason.c_str());
				return ok;
			};
			io.write = ps5::writehelper::Write; // an update is larger than what the console lets a title write at speed
			io.free = ps5::storage::DataFolder::FreeBytes;
			io.wait = [&] {
				for (int i = 0; i < 40 && !cancelled(); ++i)
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
			};
			const auto start = std::chrono::steady_clock::now();
			const ps5::updates::Result r = ps5::updates::Extract(package, titleKey, _pathToUtf8(made), io, w.progress);
			ps5::bootlog::Line("update: %s%s: %.1f MB in %.1f s, %zu files, %.1f MB written, asked again %u times", r.ok ? "downloaded" : r.error.empty() ? "cancelled" : "failed: ",
							   r.error.c_str(), double(w.progress.done.load()) / 1e6, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), r.files,
							   double(r.written) / 1e6, r.retries);
			if (!r.ok)
			{
				fs::remove_all(work, ec);
				return r.error.empty() ? Set(Stage::Finished, "Cancelled. Nothing was changed.")
									   : Set(Stage::Failed, "The update was not installed: " + r.error + ". Nothing was changed.");
			}
			Set(Stage::Installing);
			const fs::path place = mlc / fmt::format("usr/title/{:08x}/{:08x}", static_cast<uint32_t>(updateId >> 32), static_cast<uint32_t>(updateId));
			const bool swapped = TitleInfo(made).IsValid() && Swap(made, place, aside, why);
			fs::remove_all(work, ec);
			if (!swapped)
			{
				ps5::bootlog::Line("update: not put in its place: %s", why.empty() ? "Cemu can't read it" : why.c_str());
				return Set(Stage::Failed, "The update was not installed: " + (why.empty() ? std::string("it can't be read") : why) + ". Nothing was changed.");
			}
			ps5::bootlog::Line("update: v%u is in %s", package.version, _pathToUtf8(place).c_str());
			CafeTitleList::Refresh();
			Set(Stage::Finished, fmt::format("Update v{} is installed.", package.version));
		}

		class Services final : public ps5::ui::IGameUpdates
		{
		public:
			void Check(uint64_t titleId) override
			{
				StopGameUpdate(false);
				Work& w = W();
				{
					std::lock_guard lock(w.mutex);
					w.status = {};
				}
				const uint64_t updateId = (titleId & 0xFFFFFFFFull) | static_cast<uint64_t>(kUpdateType) << 32;
				const fs::path mlc = ActiveSettings::GetMlcPath();
				if ((titleId >> 32) != 0x00050000)
					return Set(Stage::Finished, "There is no update for this game.");
				if (CafeSystem::IsTitleRunning())
					return Set(Stage::Failed, "A game is running.");
				if (ps5::vfs::IsVirtual(mlc))
					return Set(Stage::Failed, "Updates can't be installed while the MLC folder is on a network share.");
				w.progress.cancel.store(false);
				w.progress.done.store(0);
				w.answer.store(-1);
				w.ended.store(false);
				w.thread = std::thread([updateId, mlc] {
					Run(updateId, mlc);
					W().ended.store(true);
				});
			}
			void Answer(bool yes) override { W().answer.store(yes ? 1 : 0); }
			void Cancel() override { W().progress.cancel.store(true); }
			ps5::ui::UpdateStatus Poll() override
			{
				std::lock_guard lock(W().mutex);
				ps5::ui::UpdateStatus status = W().status;
				if (status.stage == Stage::Downloading)
				{
					status.done = W().progress.done.load();
					status.total = W().progress.total.load();
				}
				return status;
			}
		};
	}

	ps5::ui::IGameUpdates& GameUpdates()
	{
		static Services services;
		return services;
	}

	void StopGameUpdate(bool titleEnds)
	{
		Work& w = W();
		if (!w.thread.joinable())
			return;
		w.progress.cancel.store(true);
		const auto installing = [&w] {
			std::lock_guard lock(w.mutex);
			return w.status.stage == Stage::Installing;
		};
		// As the shader caches' download: a name lookup without a network can take long, and gets three seconds
		// at the title's end.
		for (int i = 0; titleEnds && !installing() && i < 300 && !w.ended.load(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (!titleEnds || installing() || w.ended.load())
			w.thread.join();
		else
			w.thread.detach();
	}
}
