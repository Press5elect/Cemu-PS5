// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's shader caches: counted, downloaded, removed. See ShaderCacheServices.h.
#include "frontend/ShaderCacheServices.h"

#include "diag/bootlog.h"
#include "frontend/HttpFetch.h"
#include "shadercache/CacheInstall.h"

#include "Cafe/CafeSystem.h"
#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::CacheDownloadStage;

		constexpr const char* kCollection = "https://chriztr.github.io/cemu_shader_and_pipeline_caches/";

		struct Download
		{
			std::mutex mutex;
			std::thread thread;
			std::atomic<bool> cancel{false};
			std::atomic<float> progress{0.f};
			std::atomic<int> answer{-1}; // the question's: -1 none yet, 0 no, 1 yes
			std::atomic<bool> ended{true};
			std::atomic<bool> automatic{false}; // before a game: nothing is asked
			ps5::ui::CacheDownloadStatus status; // under mutex (its progress is the atomic)
		};
		Download s_download;

		// The titles whose caches the collection was asked for since Cemu was started, and when it last gave no answer.
		std::mutex s_askedMutex;
		std::set<uint64_t> s_asked;
		std::chrono::steady_clock::time_point s_noAnswer{};
		constexpr auto kNoAnswerPause = std::chrono::minutes(10);

		void Asked(uint64_t titleId)
		{
			std::lock_guard lock(s_askedMutex);
			s_asked.insert(titleId);
		}

		fs::path Transferable() { return ActiveSettings::GetCachePath("shaderCache/transferable"); }

		// The collection's version downloaded last.
		fs::path VersionFile(const fs::path& transferable, uint64_t titleId)
		{
			return transferable / fmt::format("{:016x}_download.txt", titleId);
		}

		std::string ReadVersion(const fs::path& path)
		{
			std::string text;
			if (FILE* f = std::fopen(_pathToUtf8(path).c_str(), "rb"))
			{
				char buffer[256];
				text.assign(buffer, std::fread(buffer, 1, sizeof(buffer), f));
				std::fclose(f);
			}
			return text;
		}

		void Stage(CacheDownloadStage stage, const std::string& message = {})
		{
			std::lock_guard lock(s_download.mutex);
			s_download.status.stage = stage;
			s_download.status.message = message;
		}

		// How the thread ends before anything is installed.
		void NotFetched(uint64_t titleId, const HttpAnswer& answer, const std::string& why)
		{
			if (s_download.cancel.load())
				return Stage(CacheDownloadStage::Finished, "Cancelled.");
			ps5::bootlog::Line("shadercache: download: %s", why.c_str());
			if (answer.status == 404)
				Asked(titleId);
			else
			{
				std::lock_guard lock(s_askedMutex);
				s_noAnswer = std::chrono::steady_clock::now();
			}
			if (answer.status == 404)
				return Stage(CacheDownloadStage::Finished, "The collection has no shader caches for this version of the game yet.");
			Stage(CacheDownloadStage::Failed, "Failed to connect to server");
		}

		void DownloadThread(const uint64_t titleId, const fs::path transferable, const bool hasBoth)
		{
			const std::string url = kCollection + fmt::format("{:016x}.zip", titleId);
			std::vector<uint8_t> data;
			std::string why;
			HttpAnswer answer;
			if (!HttpFetch(url, data, why, nullptr, &s_download.cancel, &answer, true))
				return NotFetched(titleId, answer, why);
			const fs::path versionFile = VersionFile(transferable, titleId);
			const std::string had = ReadVersion(versionFile);
			ps5::bootlog::Line("shadercache: download: %s: %llu bytes, version %s; downloaded before: %s", url.c_str(),
							   static_cast<unsigned long long>(answer.length), answer.etag.c_str(), had.empty() ? "none" : had.c_str());
			if (hasBoth && !had.empty() && had == answer.etag)
			{
				Asked(titleId);
				return Stage(CacheDownloadStage::Finished, "No updates available. The newest shader caches for this game are installed.");
			}
			{
				std::lock_guard lock(s_download.mutex);
				s_download.status.bytes = answer.length;
				s_download.status.newer = !had.empty();
				if (!s_download.automatic.load())
					s_download.status.stage = CacheDownloadStage::Question;
			}
			while (s_download.answer.load() < 0 && !s_download.cancel.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			if (s_download.answer.load() != 1)
				return Stage(CacheDownloadStage::Finished, "Cancelled.");
			Stage(CacheDownloadStage::Downloading);
			// into memory: only the merged caches are written to the storage
			if (!HttpFetch(url, data, why, &s_download.progress, &s_download.cancel, &answer))
				return NotFetched(titleId, answer, why);
			s_download.progress.store(0.f);
			Stage(CacheDownloadStage::Installing);
			const auto start = std::chrono::steady_clock::now();
			const ps5::shadercache::InstallResult r =
				ps5::shadercache::Install(data.data(), data.size(), transferable, titleId, &s_download.progress, &s_download.cancel);
			if (!r.ok)
			{
				ps5::bootlog::Line("shadercache: download: not installed (%s); what was cached is kept", r.error.c_str());
				if (r.error == "cancelled")
					return Stage(CacheDownloadStage::Finished, "Cancelled. What was cached for this game is kept.");
				return Stage(CacheDownloadStage::Failed, "The shader caches could not be installed: " + r.error + ". What was cached for this game is kept.");
			}
			ps5::bootlog::Line("shadercache: download: installed in %lld ms: shaders %zu + %zu new = %zu, pipelines %zu + %zu new = %zu, %llu bytes written",
							   static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()),
							   r.had.shaders, r.added.shaders, r.now.shaders, r.had.pipelines, r.added.pipelines, r.now.pipelines,
							   static_cast<unsigned long long>(r.bytesWritten));
			if (!answer.etag.empty())
			{
				FILE* f = std::fopen(_pathToUtf8(versionFile).c_str(), "wb");
				const bool wrote = f && std::fwrite(answer.etag.data(), 1, answer.etag.size(), f) == answer.etag.size();
				if ((f && std::fclose(f) != 0) || !wrote)
					ps5::bootlog::Line("shadercache: download: its version could not be kept; the next check offers it again");
			}
			Asked(titleId);
			if (!r.added.shaders && !r.added.pipelines)
				return Stage(CacheDownloadStage::Finished, "This console has everything in them cached already.");
			Stage(CacheDownloadStage::Finished, fmt::format("{} shaders and {} pipelines were added. The next start of the game compiles them once and can take several minutes.",
															r.added.shaders, r.added.pipelines));
		}

		// The files of Cemu's "Remove shader caches" (wxGameList.cpp, _getCachesPaths) that this title has, and
		// the downloaded version's.
		std::vector<fs::path> CacheFiles(uint64_t titleId)
		{
			std::vector<fs::path> files;
			std::error_code ec;
			for (const fs::path& path : {ActiveSettings::GetCachePath("shaderCache/driver/vk/{:016x}.bin", titleId),
										 ActiveSettings::GetCachePath("shaderCache/precompiled/{:016x}_spirv.bin", titleId),
										 ps5::shadercache::ShadersFile(Transferable(), titleId), ps5::shadercache::PipelinesFile(Transferable(), titleId),
										 VersionFile(Transferable(), titleId)})
				if (fs::exists(path, ec))
					files.push_back(path);
			return files;
		}

		class Services final : public ps5::ui::IShaderCaches
		{
		public:
			ps5::ui::ShaderCacheInfo Info(uint64_t titleId) override
			{
				const ps5::shadercache::Counts counts = ps5::shadercache::CountCaches(Transferable(), titleId);
				return {counts.shaders, counts.pipelines, !CacheFiles(titleId).empty()};
			}

			void StartDownload(uint64_t titleId) override { Start(titleId, false); }

			bool DownloadBeforeStart(uint64_t titleId) override
			{
				{
					std::lock_guard lock(s_askedMutex);
					if (s_asked.contains(titleId))
						return false;
					if (s_noAnswer.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() - s_noAnswer < kNoAnswerPause)
						return false;
				}
				ps5::bootlog::Line("shadercache: download: looked for before the game %016llx starts", static_cast<unsigned long long>(titleId));
				return Start(titleId, true);
			}

			bool Start(uint64_t titleId, bool automatic)
			{
				if (CafeSystem::IsTitleRunning())
					return false;
				s_download.cancel.store(true);
				if (s_download.thread.joinable())
					s_download.thread.join();
				{
					std::lock_guard lock(s_download.mutex);
					s_download.status = {};
					s_download.status.stage = CacheDownloadStage::Checking;
				}
				s_download.cancel.store(false);
				s_download.answer.store(automatic ? 1 : -1);
				s_download.automatic.store(automatic);
				s_download.progress.store(0.f);
				s_download.ended.store(false);
				const ps5::shadercache::Counts counts = ps5::shadercache::CountCaches(Transferable(), titleId);
				s_download.thread = std::thread([titleId, folder = Transferable(), hasBoth = counts.shaders && counts.pipelines] {
					DownloadThread(titleId, folder, hasBoth);
					s_download.ended.store(true);
				});
				return true;
			}

			void Answer(bool yes) override { s_download.answer.store(yes ? 1 : 0); }

			void CancelDownload() override
			{
				s_download.cancel.store(true);
				ps5::bootlog::Line("shadercache: download: cancelled (by the player, or no answer in time before a game)");
			}

			ps5::ui::CacheDownloadStatus PollDownload() override
			{
				std::lock_guard lock(s_download.mutex);
				ps5::ui::CacheDownloadStatus status = s_download.status;
				status.progress = s_download.progress.load();
				return status;
			}

			bool Remove(uint64_t titleId, std::string& error) override
			{
				if (CafeSystem::IsTitleRunning())
				{
					error = "a game is running";
					return false;
				}
				{
					std::lock_guard lock(s_askedMutex);
					s_asked.erase(titleId);
				}
				size_t removed = 0;
				for (const fs::path& path : CacheFiles(titleId))
				{
					std::error_code ec;
					fs::remove(path, ec);
					if (ec)
						error += (error.empty() ? "" : ", ") + _pathToUtf8(path.filename()) + ": " + ec.message();
					else
						++removed;
				}
				ps5::bootlog::Line("shadercache: removed for %016llx: %zu files%s%s", static_cast<unsigned long long>(titleId), removed,
								   error.empty() ? "" : "; not removed: ", error.c_str());
				return error.empty();
			}
		};

		Services s_services;
	}

	ps5::ui::IShaderCaches& ShaderCaches()
	{
		return s_services;
	}

	void StopShaderCacheDownload(bool titleEnds)
	{
		if (!s_download.thread.joinable())
			return;
		s_download.cancel.store(true);
		bool installing = false;
		{
			std::lock_guard lock(s_download.mutex);
			installing = s_download.status.stage == CacheDownloadStage::Installing;
		}
		// Files being put in place are waited for. A name lookup without a network can take long: at the
		// title's end it gets three seconds; before a game nothing it does can touch the caches any more.
		for (int i = 0; titleEnds && !installing && i < 300 && !s_download.ended.load(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (installing || s_download.ended.load())
			s_download.thread.join();
		else if (titleEnds)
			s_download.thread.detach();
	}
}
