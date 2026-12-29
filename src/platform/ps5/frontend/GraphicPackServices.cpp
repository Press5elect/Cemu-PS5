// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's graphic packs for the launcher and the In-Game Menu. See GraphicPackServices.h.
#include "frontend/GraphicPackServices.h"

#include "diag/bootlog.h"
#include "frontend/HttpFetch.h"
#include "frontend/LauncherConfig.h"
#include "gfxpack/MiniJson.h"
#include "gfxpack/PackInstall.h"
#include "vfs/CemuVfs.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Latte/Core/LatteAsyncCommands.h"
#include "Common/version.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "util/helpers/helpers.h"

#include <boost/algorithm/string.hpp>

#include <atomic>
#include <chrono>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <thread>

extern std::vector<fs::path> g_ps5GraphicPackFolders; // GraphicPack2.cpp's PS5 hunk

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::PackDownloadStage;

		GraphicPackPtr Find(const std::string& id)
		{
			for (const auto& gp : GraphicPack2::GetGraphicPacks())
				if (gp->GetNormalizedPathString() == id)
					return gp;
			return nullptr;
		}

		bool RunningWith(const GraphicPackPtr& gp)
		{
			return CafeSystem::IsTitleRunning() && gp->ContainsTitleId(CafeSystem::GetForegroundTitleId());
		}

		// GraphicPacksWindow2::DeleteShadersFromRuntimeCache and ReloadPack, as Cemu has them
		void DeleteShadersFromRuntimeCache(const GraphicPackPtr& gp)
		{
			for (const auto& shader : gp->GetCustomShaders())
			{
				LatteConst::ShaderType type = LatteConst::ShaderType::Pixel;
				if (shader.type == GraphicPack2::GP_SHADER_TYPE::VERTEX)
					type = LatteConst::ShaderType::Vertex;
				else if (shader.type == GraphicPack2::GP_SHADER_TYPE::GEOMETRY)
					type = LatteConst::ShaderType::Geometry;
				LatteAsyncCommands_queueDeleteShader(shader.shader_base_hash, shader.shader_aux_hash, type);
			}
		}

		void ReloadPack(const GraphicPackPtr& gp)
		{
			if (gp->HasShaders() || gp->HasPatches() || gp->HasCustomVSyncFrequency())
				if (gp->Reload())
					DeleteShadersFromRuntimeCache(gp);
		}

		// The game's name is the first part of a pack's path in Cemu's tree; the folder is what lies
		// between it and the pack's own name (a universal pack's first part is kept: it has no game).
		std::string FolderOf(const GraphicPackPtr& gp)
		{
			std::vector<std::string> parts;
			for (const auto& token : TokenizeView(gp->GetVirtualPath(), '/'))
				parts.emplace_back(token);
			std::string folder;
			const size_t first = gp->IsUniversal() ? 0 : 1;
			for (size_t i = first; i + 1 < parts.size(); ++i)
				folder += (folder.empty() ? "" : " / ") + parts[i];
			return folder;
		}

		ps5::ui::PackInfo InfoOf(const GraphicPackPtr& gp)
		{
			ps5::ui::PackInfo info;
			info.id = gp->GetNormalizedPathString();
			info.name = gp->GetName();
			info.folder = FolderOf(gp);
			info.description = gp->GetDescription();
			info.enabled = gp->IsEnabled();
			info.defaultEnabled = gp->IsDefaultEnabled();
			info.activated = gp->IsActivated();
			info.needsRestart = gp->RequiresRestart(true, false);
			info.vsyncFrequency = gp->HasCustomVSyncFrequency() ? gp->GetCustomVSyncFrequency() : 0;
			// GraphicPacksWindow2::LoadPresetSelections: a box for each category with a visible preset
			std::vector<std::string> order;
			auto categorized = gp->GetCategorizedPresets(order);
			for (const auto& category : order)
			{
				ps5::ui::PackPresetBox box;
				box.category = category;
				for (const auto& preset : categorized[category])
				{
					if (!preset->visible)
						continue;
					if (preset->active)
						box.active = static_cast<int>(box.presets.size());
					box.presets.push_back(preset->name);
				}
				if (!box.presets.empty())
					info.presets.push_back(std::move(box));
			}
			return info;
		}

		// ---- the download (DownloadGraphicPacksWindow::UpdateThread)

		struct Download
		{
			std::mutex mutex;
			std::thread thread;
			std::atomic<bool> cancel{false};
			std::atomic<float> progress{0.f};
			std::atomic<int> answer{-1}; // the question's: -1 none yet, 0 no, 1 yes
			std::atomic<bool> automatic{false}; // the title's start asked for it, not the player
			std::atomic<bool> ended{true};		// the thread has nothing left to do
			bool replaced = false;				// under mutex: packs were there before
			PackDownloadStage stage = PackDownloadStage::Idle; // under mutex
			std::string message, release;
			bool finished = false; // the thread is done and its packs not yet loaded again (main thread)
		};
		Download s_download;

		void SetStage(PackDownloadStage stage, const std::string& message = {})
		{
			std::lock_guard lock(s_download.mutex);
			s_download.stage = stage;
			if (!message.empty())
				s_download.message = message;
		}

		bool Fetch(const std::string& url, std::vector<uint8_t>& out, std::string& why)
		{
			return HttpFetch(url, out, why, &s_download.progress, &s_download.cancel);
		}

		void DownloadThread()
		{
			const fs::path graphicPacks = ActiveSettings::GetUserDataPath("graphicPacks");
			std::vector<uint8_t> data;
			std::string why;
			// get github url
			char query[160];
			std::snprintf(query, sizeof(query), "https://cemu.info/api2/query_graphicpack_url.php?version=%d.%d.%d&t=%u", EMULATOR_VERSION_MAJOR,
						  EMULATOR_VERSION_MINOR, EMULATOR_VERSION_PATCH, static_cast<unsigned>(std::time(nullptr)));
			std::string api;
			if (Fetch(query, data, why))
				api.assign(data.begin(), data.end());
			while (!api.empty() && (api.back() == '\n' || api.back() == '\r' || api.back() == ' '))
				api.pop_back();
			if (api.rfind("https://", 0) != 0 || api.find_first_of(" \r\n") != std::string::npos)
			{
				ps5::bootlog::Line("gfxpack: download: cemu.info gave no address (%s); GitHub's default", why.empty() ? "an answer that is no URL" : why.c_str());
				api = "https://api.github.com/repos/cemu-project/cemu_graphic_packs/releases/latest";
			}
			if (s_download.cancel.load())
				return SetStage(PackDownloadStage::Finished, "Cancelled.");
			// github API request
			if (!Fetch(api, data, why))
			{
				ps5::bootlog::Line("gfxpack: download: %s: %s", api.c_str(), why.c_str());
				return SetStage(s_download.cancel.load() ? PackDownloadStage::Finished : PackDownloadStage::Failed,
								s_download.cancel.load() ? "Cancelled." : ps5::ui::kPackConnectFailed);
			}
			ps5::gfxpack::JsonValue json;
			std::string error;
			const ps5::gfxpack::JsonValue* name = nullptr;
			const ps5::gfxpack::JsonValue* url = nullptr;
			if (ps5::gfxpack::ParseJson(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()), json, error))
			{
				name = json.Member("name");
				const ps5::gfxpack::JsonValue* assets = json.Member("assets");
				const ps5::gfxpack::JsonValue* asset = assets ? assets->At(0) : nullptr;
				url = asset ? asset->Member("browser_download_url") : nullptr;
			}
			if (!name || !name->String() || !url || !url->String())
			{
				ps5::bootlog::Line("gfxpack: download: GitHub's answer could not be read (%s)", error.empty() ? "no name or asset" : error.c_str());
				return SetStage(PackDownloadStage::Failed, "GitHub's answer about the latest release could not be read.");
			}
			const std::string release = *name->String();
			{
				std::lock_guard lock(s_download.mutex);
				s_download.release = release;
			}
			// check version
			const std::string installed = ps5::gfxpack::DownloadedRelease(graphicPacks);
			ps5::bootlog::Line("gfxpack: download: the latest release is %s; downloaded: %s", release.c_str(), installed.empty() ? "none" : installed.c_str());
			if (!installed.empty() && boost::iequals(installed, release))
				return SetStage(PackDownloadStage::Finished, ps5::ui::kPackNoUpdates);
			// Cemu's question; the check at the title's start takes a newer release by itself
			if (!installed.empty() && !s_download.automatic.load())
			{
				SetStage(PackDownloadStage::Question);
				while (s_download.answer.load() < 0 && !s_download.cancel.load())
					std::this_thread::sleep_for(std::chrono::milliseconds(20));
				if (s_download.answer.load() != 1)
					return SetStage(PackDownloadStage::Finished, "Cancelled.");
			}
			// download zip (into memory: nothing of it is written to the storage)
			s_download.progress.store(0.f);
			SetStage(PackDownloadStage::Downloading);
			if (!Fetch(*url->String(), data, why))
			{
				ps5::bootlog::Line("gfxpack: download: %s: %s", url->String()->c_str(), why.c_str());
				return SetStage(s_download.cancel.load() ? PackDownloadStage::Finished : PackDownloadStage::Failed,
								s_download.cancel.load() ? "Cancelled." : ps5::ui::kPackConnectFailed);
			}
			ps5::bootlog::Line("gfxpack: download: %zu bytes; extracting", data.size());
			s_download.progress.store(0.f);
			SetStage(PackDownloadStage::Extracting);
			if (s_download.cancel.load()) // StopGraphicPackDownload does not wait for a stage before this one
				return SetStage(PackDownloadStage::Finished, "Cancelled.");
			const ps5::gfxpack::InstallResult installedNow =
				ps5::gfxpack::InstallRelease(data.data(), data.size(), graphicPacks, release, &s_download.progress, &s_download.cancel);
			if (!installedNow.ok)
			{
				ps5::bootlog::Line("gfxpack: download: not installed (%s); the packs that were there are kept", installedNow.error.c_str());
				if (installedNow.error == "cancelled")
					return SetStage(PackDownloadStage::Finished, "Cancelled. The community patches that were there are kept.");
				return SetStage(PackDownloadStage::Failed, "The community patches could not be installed: " + installedNow.error + ". The community patches that were there are kept.");
			}
			ps5::bootlog::Line("gfxpack: download: %s installed: %zu files, %llu bytes, in %s", release.c_str(), installedNow.files,
							   static_cast<unsigned long long>(installedNow.bytes), _pathToUtf8(graphicPacks / "downloadedGraphicPacks").c_str());
			std::lock_guard lock(s_download.mutex);
			s_download.finished = true;
			s_download.replaced = !installed.empty();
			s_download.stage = PackDownloadStage::Extracting; // until the packs are loaded again (PollDownload)
		}

		class Services final : public ps5::ui::IGraphicPacks
		{
		public:
			std::vector<ps5::ui::PackInfo> PacksFor(uint64_t titleId) override
			{
				std::vector<GraphicPackPtr> packs;
				for (const auto& gp : GraphicPack2::GetGraphicPacks())
					if (gp->ContainsTitleId(titleId))
						packs.push_back(gp);
				// Cemu's tree: by path
				std::stable_sort(packs.begin(), packs.end(), [](const GraphicPackPtr& a, const GraphicPackPtr& b) {
					const std::string fa = FolderOf(a), fb = FolderOf(b);
					return fa != fb ? fa < fb : a->GetName() < b->GetName();
				});
				std::vector<ps5::ui::PackInfo> out;
				for (const auto& gp : packs)
					out.push_back(InfoOf(gp));
				return out;
			}

			size_t Count() override { return GraphicPack2::GetGraphicPacks().size(); }

			// GraphicPacksWindow2::OnTreeChoiceChanged
			bool SetEnabled(const std::string& id, bool on) override
			{
				const GraphicPackPtr gp = Find(id);
				if (!gp)
					return true;
				gp->SetEnabled(on);
				gp->ps5ChangeOwnChoice(on);
				m_dirty = true;
				const bool requiresRestart = gp->RequiresRestart(true, false);
				const bool running = RunningWith(gp);
				// One that changes resolutions waits whole for the restart: its patches and shaders on textures made
				// without it (or the other way round) draw a broken picture until then.
				if (running && requiresRestart)
				{
					if (gp->IsActivated() == on)
						m_restart.erase(id); // as the game runs with it again
					else
						m_restart.insert(id);
				}
				else if (running && on)
				{
					GraphicPack2::ActivateGraphicPack(gp);
					ReloadPack(gp);
				}
				else if (running)
				{
					DeleteShadersFromRuntimeCache(gp);
					GraphicPack2::DeactivateGraphicPack(gp);
				}
				ps5::bootlog::Line("gfxpack: %s turned %s%s", gp->GetVirtualPath().c_str(), on ? "on" : "off",
								   !running ? " (for the next start)" : requiresRestart ? " (a restart of the game is needed)" : " (applied now)");
				return !(running && requiresRestart);
			}

			// GraphicPacksWindow2::OnActivePresetChanged
			bool SetPreset(const std::string& id, const std::string& category, const std::string& preset) override
			{
				const GraphicPackPtr gp = Find(id);
				if (!gp)
					return true;
				gp->SetActivePreset(category, preset);
				gp->ps5ChangeOwnChoice(category, preset);
				m_dirty = true;
				const bool running = RunningWith(gp) && gp->IsActivated();
				const bool requiresRestart = gp->RequiresRestart(false, true);
				if (running && !requiresRestart)
					ReloadPack(gp);
				else if (running)
					m_restartPresets.insert(id);
				ps5::bootlog::Line("gfxpack: %s: %s%s%s", gp->GetVirtualPath().c_str(), category.empty() ? "" : (category + ": ").c_str(), preset.c_str(),
								   !running ? "" : requiresRestart ? " (a restart of the game is needed)" : " (applied now)");
				return !(running && requiresRestart);
			}

			bool RestartPending() override { return !m_restart.empty() || !m_restartPresets.empty(); }
			void GameStarted()
			{
				m_restart.clear();
				m_restartPresets.clear();
			}

			// GraphicPacksWindow2::SaveStateToConfig, keeping the entries of packs not loaded now (a USB
			// drive not there today); one turned off that Cemu would turn on by itself is kept "_disabled".
			void Save() override
			{
				if (!m_dirty)
					return;
				m_dirty = false;
				auto& data = GetConfigHandle().data();
				for (const auto& gp : GraphicPack2::GetGraphicPacks())
				{
					const fs::path key = _utf8ToPath(gp->GetNormalizedPathString());
					data.graphic_pack_entries.erase(key);
					data.graphic_pack_entries.erase(gp->GetRulesPath().lexically_normal());
					const auto own = gp->ps5OwnChoice(); // not a save state's
					if (own.enabled)
					{
						auto& entry = data.graphic_pack_entries[key];
						for (const auto& [category, preset] : own.presets)
							entry.try_emplace(category, preset);
					}
					else if (gp->IsDefaultEnabled())
						data.graphic_pack_entries[key].try_emplace("_disabled", "false");
				}
				const bool saved = GetConfigHandle().Save();
				ps5::bootlog::Line("gfxpack: the packs' settings %s settings.xml", saved ? "saved to" : "could NOT be saved to");
			}

			std::string DownloadedRelease() override
			{
				return ps5::gfxpack::DownloadedRelease(ActiveSettings::GetUserDataPath("graphicPacks"));
			}

			bool GameRunning() override { return CafeSystem::IsTitleRunning(); }

			void StartDownload() override
			{
				if (CafeSystem::IsTitleRunning())
					return;
				if (m_automatic == Automatic::Running && !s_download.ended.load())
				{
					// the start's download is under way: the player watches it now
					ps5::bootlog::Line("gfxpack: download: the player opened the one under way");
					m_automatic = Automatic::Ended;
					return;
				}
				m_automatic = Automatic::Ended;
				ps5::bootlog::Line("gfxpack: download: asked for by the user");
				Begin(false);
			}

			// The community packs at the title's start: downloaded when there are none, else only looked whether
			// there is a newer release (two small answers), and that one taken. Quiet when it cannot: the boot log
			// says why. Two more tries, 20 s apart, for a network that is not up yet.
			bool AutomaticUpdate(std::string& notice) override
			{
				if (m_automatic == Automatic::Ended || CafeSystem::IsTitleRunning())
					return false;
				const auto now = std::chrono::steady_clock::now();
				if (m_automatic == Automatic::Pending)
				{
					if (!s_download.ended.load() || now < m_nextTry)
						return false;
					ps5::bootlog::Line("gfxpack: download: the check at the start");
					m_automatic = Automatic::Running;
					m_told = false;
					Begin(true);
					return false;
				}
				const ps5::ui::PackDownloadStatus status = PollDownload();
				if (status.stage == PackDownloadStage::Downloading && !m_told)
				{
					m_told = true;
					notice = "Downloading the community patches...";
					return true;
				}
				if (status.stage == PackDownloadStage::Failed)
				{
					m_automatic = ++m_tries < 3 ? Automatic::Pending : Automatic::Ended;
					m_nextTry = now + std::chrono::seconds(20);
					return false;
				}
				if (status.stage != PackDownloadStage::Finished)
					return false;
				m_automatic = Automatic::Ended;
				if (!m_loaded)
					return false; // no newer release
				m_loaded = false;
				notice = m_removed		? "The community patches were updated. Some you had on are gone: set them up again."
						 : m_replaced	? "The community patches were updated."
										: "The community patches are ready.";
				return true;
			}

			// The download stopped before a game starts or the data moves: asked again when the launcher is back.
			void Stopped()
			{
				if (m_automatic == Automatic::Running)
					m_automatic = Automatic::Pending;
			}

			void Answer(bool yes) override { s_download.answer.store(yes ? 1 : 0); }
			void CancelDownload() override
			{
				s_download.cancel.store(true);
				ps5::bootlog::Line("gfxpack: download: cancelled by the user");
			}

			ps5::ui::PackDownloadStatus PollDownload() override
			{
				bool finished = false;
				{
					std::lock_guard lock(s_download.mutex);
					finished = s_download.finished;
					s_download.finished = false;
				}
				if (finished)
				{
					Save(); // a change not saved yet would be lost
					// GraphicPacksWindow2::OnCheckForUpdates: the packs loaded again, the ones on before that
					// are gone named
					std::map<std::string, std::string> enabledBefore;
					for (const auto& gp : GraphicPack2::GetGraphicPacks())
						if (gp->IsEnabled())
							enabledBefore.emplace(gp->GetNormalizedPathString(), gp->GetVirtualPath());
					if (s_download.thread.joinable())
						s_download.thread.join();
					ReloadGraphicPacks("a download finished");
					for (const auto& gp : GraphicPack2::GetGraphicPacks())
						enabledBefore.erase(gp->GetNormalizedPathString());
					for (const auto& [id, path] : enabledBefore)
						ps5::bootlog::Line("gfxpack: %s was on and is not in the new release", path.c_str());
					m_loaded = true;
					m_replaced = s_download.replaced;
					m_removed = !enabledBefore.empty();
					std::string message = "The community patches of " + s_download.release + " are installed.";
					if (!enabledBefore.empty())
					{
						message = std::string(ps5::ui::kPackRemovedWarning) + " ";
						bool first = true;
						for (const auto& [id, path] : enabledBefore)
						{
							message += (first ? "" : ", ") + path;
							first = false;
						}
						message += ". " + std::string(ps5::ui::kPackSetUpAgain);
					}
					SetStage(PackDownloadStage::Finished, message);
				}
				ps5::ui::PackDownloadStatus status;
				std::lock_guard lock(s_download.mutex);
				status.stage = s_download.stage;
				status.message = s_download.message;
				status.release = s_download.release;
				status.progress = s_download.progress.load();
				return status;
			}

		private:
			void Begin(bool automatic)
			{
				s_download.cancel.store(true);
				if (s_download.thread.joinable())
					s_download.thread.join();
				{
					std::lock_guard lock(s_download.mutex);
					s_download.stage = PackDownloadStage::Checking;
					s_download.message.clear();
					s_download.release.clear();
					s_download.finished = false;
				}
				m_loaded = false;
				s_download.automatic.store(automatic);
				s_download.cancel.store(false);
				s_download.answer.store(-1);
				s_download.progress.store(0.f);
				s_download.ended.store(false);
				s_download.thread = std::thread([] {
					DownloadThread();
					s_download.ended.store(true);
				});
			}

			enum class Automatic : uint8_t { Pending, Running, Ended } m_automatic = Automatic::Pending;
			int m_tries = 0;
			std::chrono::steady_clock::time_point m_nextTry{};
			bool m_told = false, m_loaded = false, m_replaced = false, m_removed = false;
			bool m_dirty = false;
			std::set<std::string> m_restart, m_restartPresets; // turned on or off; another preset
		};

		Services s_services;
	}

	ps5::ui::IGraphicPacks& GraphicPacks()
	{
		return s_services;
	}

	void ApplyGraphicPackFolders()
	{
		g_ps5GraphicPackFolders.clear();
		for (const std::string& folder : GraphicPackFolders())
			g_ps5GraphicPackFolders.push_back(_utf8ToPath(folder));
	}

	void ReloadGraphicPacks(const char* why)
	{
		if (CafeSystem::IsTitleRunning())
			return;
		ApplyGraphicPackFolders();
		GraphicPack2::ClearGraphicPacks();
		GraphicPack2::LoadAll();
		size_t on = 0;
		for (const auto& gp : GraphicPack2::GetGraphicPacks())
			on += gp->IsEnabled() ? 1 : 0;
		ps5::bootlog::Line("gfxpack: loaded again (%s): %zu packs from graphicPacks and %zu Graphic Pack Folders, %zu on", why,
						   GraphicPack2::GetGraphicPacks().size(), g_ps5GraphicPackFolders.size(), on);
	}

	void LogGraphicPacksAtStart(uint64_t titleId)
	{
		s_services.GameStarted();
		size_t forGame = 0;
		for (const auto& gp : GraphicPack2::GetGraphicPacks())
			forGame += gp->ContainsTitleId(titleId) && !gp->IsUniversal() ? 1 : 0;
		size_t active = 0;
		for (const auto& gp : GraphicPack2::GetActiveGraphicPacks())
		{
			++active;
			std::string presets;
			for (const auto& preset : gp->GetActivePresets())
				presets += (presets.empty() ? "" : ", ") + (preset->category.empty() ? std::string() : preset->category + ": ") + preset->name;
			ps5::bootlog::Line("gfxpack: active: %s%s%s%s%s", gp->GetVirtualPath().c_str(), presets.empty() ? "" : " [", presets.c_str(),
							   presets.empty() ? "" : "]", gp->HasCustomVSyncFrequency() ? (" (vsyncFrequency " + std::to_string(gp->GetCustomVSyncFrequency()) + ")").c_str() : "");
		}
		ps5::bootlog::Line("gfxpack: %zu packs for this game, %zu active", forGame, active);
	}

	void StopGraphicPackDownload(bool titleEnds)
	{
		if (!s_download.thread.joinable())
			return;
		s_download.cancel.store(true);
		if (titleEnds)
		{
			// a name lookup without a network can take long: the title does not wait for it
			for (int i = 0; i < 300 && !s_download.ended.load(); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			if (s_download.ended.load())
				s_download.thread.join();
			else
				s_download.thread.detach();
			return;
		}
		PackDownloadStage stage;
		{
			std::lock_guard lock(s_download.mutex);
			stage = s_download.stage;
		}
		// on the network nothing is put in place any more (`cancel` is looked at before): it ends by itself
		if (stage == PackDownloadStage::Extracting || s_download.ended.load())
			s_download.thread.join();
		s_services.PollDownload(); // packs put in place just now are loaded
		s_services.Stopped();
	}
}
