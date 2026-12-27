// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Saves page's work. See SaveServices.h.
#include "frontend/SaveServices.h"

#include "diag/bootlog.h"
#include "frontend/CemuLibrary.h"
#include "frontend/ModServices.h"
#include "saves/Saves.h"

#include "Cafe/Account/Account.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "config/ActiveSettings.h"

#include <boost/nowide/convert.hpp>

#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <mutex>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		// The game's meta/<name>, through a mount of its own as the library reads its icons.
		bool GameMeta(uint64_t titleId, const std::string& name, std::vector<uint8_t>& out)
		{
			TitleInfo title;
			if (!CafeTitleList::GetFirstByTitleId(titleId, title) || !title.IsValid())
				return false;
			const std::string mount = TitleInfo::GetUniqueTempMountingPath();
			if (!title.Mount(mount, "", FSC_PRIORITY_BASE))
				return false;
			auto data = fsc_extractFile(fmt::format("{}/meta/{}", mount, name).c_str());
			title.Unmount(mount);
			if (!data)
				return false;
			out.assign(data->begin(), data->end());
			return true;
		}

		ps5::saves::Store Store()
		{
			std::string mlc = _pathToUtf8(ActiveSettings::GetMlcPath());
			while (mlc.size() > 1 && mlc.back() == '/')
				mlc.pop_back();
			return ps5::saves::Store(mlc, ConsoleFiles(), GameMeta);
		}

		int64_t Now() { return static_cast<int64_t>(std::time(nullptr)); }

		class SaveServices final : public ps5::ui::ISaves
		{
		public:
			std::vector<ps5::ui::SaveRow> List(uint64_t titleId) override
			{
				std::vector<ps5::ui::SaveRow> rows;
				for (const ps5::saves::Save& save : Store().List(titleId))
				{
					ps5::ui::SaveRow row{save.account, save.bytes, save.files, {}};
					const std::time_t t = static_cast<std::time_t>(save.changed);
					std::tm tm{};
					if (save.changed > 0 && gmtime_r(&t, &tm)) // as the library's list
						row.changed = {static_cast<uint16_t>(tm.tm_year + 1900), static_cast<uint8_t>(tm.tm_mon + 1), static_cast<uint8_t>(tm.tm_mday)};
					rows.push_back(row);
				}
				return rows;
			}
			std::vector<ps5::ui::AccountEntry> Accounts() override
			{
				std::vector<ps5::ui::AccountEntry> accounts;
				std::lock_guard lock(AccountsLock());
				const uint32_t active = Account::GetCurrentAccount().GetPersistentId();
				for (const Account& account : Account::GetAccounts())
					accounts.push_back({account.GetPersistentId(), boost::nowide::narrow(std::wstring(account.GetMiiName())), account.GetPersistentId() == active});
				return accounts;
			}
			void Copy(uint64_t titleId, uint32_t from, uint32_t to) override
			{
				Begin(titleId, fmt::format("{:08x} copied to {:08x}", from, to), true, [=, this] { return Store().Copy(titleId, from, to, m_progress, m_cancel); });
			}
			void Export(uint64_t titleId, uint32_t account, const std::string& folder, const std::string& name) override
			{
				const int64_t now = Now();
				const std::time_t t = static_cast<std::time_t>(now);
				std::tm tm{};
				char date[16] = "";
				if (localtime_r(&t, &tm))
					std::strftime(date, sizeof(date), " %Y-%m-%d", &tm);
				Begin(titleId, fmt::format("{:08x} exported to {}", account, folder), false,
					  [=, this, file = name + date] { return Store().Export(titleId, account, folder, file, now, m_progress, m_cancel); });
			}
			void Import(uint64_t titleId, uint32_t account, const std::string& source, bool anyGame) override
			{
				Begin(titleId, fmt::format("{:08x} imported{}", account, anyGame ? " (said to be another game's)" : ""), true,
					  [=, this] { return Store().Import(titleId, account, source, anyGame, Now(), m_progress, m_cancel); });
			}
			void Delete(uint64_t titleId, uint32_t account) override
			{
				Begin(titleId, fmt::format("{:08x} deleted", account), true, [=] { return Store().Delete(titleId, account); });
			}
			void CancelWork() override { m_cancel.store(true); }
			ps5::ui::SaveWork PollWork() override
			{
				ps5::ui::SaveWork work;
				{
					std::lock_guard lock(m_mutex);
					m_work.progress = m_progress.load();
					work = m_work;
					if (work.stage == ps5::ui::SaveWork::Stage::Idle || work.stage == ps5::ui::SaveWork::Stage::Working)
						return work;
					m_work = {};
				}
				m_thread.join();
				if (m_changes)
					CafeSaveList::Refresh(); // the library's list follows it
				return work;
			}
			void Stop()
			{
				m_cancel.store(true);
				if (m_thread.joinable())
					m_thread.join();
				std::lock_guard lock(m_mutex);
				m_work = {};
			}

		private:
			void Begin(uint64_t titleId, std::string what, bool changes, std::function<ps5::saves::Result()> job)
			{
				Stop();
				m_cancel.store(false);
				m_progress.store(0.f);
				m_changes = changes;
				{
					std::lock_guard lock(m_mutex);
					m_work.stage = ps5::ui::SaveWork::Stage::Working;
				}
				m_thread = std::thread([this, titleId, what = std::move(what), job = std::move(job)] {
					const auto start = std::chrono::steady_clock::now();
					const ps5::saves::Result result = job();
					ps5::bootlog::Line("saves: %016llx: %s: %s (%zu files, %.1f MB, %.1f s)", static_cast<unsigned long long>(titleId), what.c_str(),
									   result.ok ? "done" : result.message.c_str(), result.files, double(result.bytes) / double(1 << 20),
									   std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
					std::lock_guard lock(m_mutex);
					m_work.stage = result.ok ? ps5::ui::SaveWork::Stage::Done : result.otherGame ? ps5::ui::SaveWork::Stage::OtherGame : ps5::ui::SaveWork::Stage::Failed;
					m_work.message = result.message;
				});
			}

			std::thread m_thread;
			std::atomic<bool> m_cancel{false};
			std::atomic<float> m_progress{0.f};
			bool m_changes = false; // the job writes to the MLC
			std::mutex m_mutex;		// m_work
			ps5::ui::SaveWork m_work;
		};

		SaveServices& Services()
		{
			static SaveServices* const services = new SaveServices; // the process ends without destructors
			return *services;
		}
	}

	ps5::ui::ISaves& Saves() { return Services(); }
	void StopSaveWork() { Services().Stop(); }
}
