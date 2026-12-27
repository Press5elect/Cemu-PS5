// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Mods page's work and the mods at a game's start. See ModServices.h.
#include "frontend/ModServices.h"

#include "diag/bootlog.h"
#include "mods/Mods.h"
#include "storage/DataFolder.h"
#include "storage/WriteHelper.h"
#include "vfs/CemuVfs.h"
#include "vfs/ps5_vfs.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/OS/libs/cemuextend/cemuextend.h"
#include "Cemu/CemuExtend/CemodAccess.h"
#include "config/ActiveSettings.h"

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>

namespace ps5::frontend
{
	// frontend/GraphicPackServices.cpp
	void ReloadGraphicPacks(const char* why);

	namespace
	{
		constexpr sint32 kPriority = 1'000'000; // Cemu's graphic packs have 100, or what their rules.txt says

		class ShareReader final : public ps5::mods::Reader
		{
		public:
			explicit ShareReader(std::unique_ptr<ps5vfs_reader> file) : m_file(std::move(file)) {}
			uint64_t Size() const override { return static_cast<uint64_t>(std::max<int64_t>(m_file->size(), 0)); }
			bool Read(void* out, size_t size, uint64_t offset) override
			{
				for (size_t at = 0; at < size;)
				{
					const int64_t n = m_file->read_at(static_cast<char*>(out) + at, size - at, offset + at);
					if (n <= 0)
						return false;
					at += static_cast<size_t>(n);
				}
				return true;
			}

		private:
			std::unique_ptr<ps5vfs_reader> m_file;
		};

		ps5::mods::Store Store()
		{
			ps5::mods::Files files = ConsoleFiles();
			files.checkPackage = [](const std::string& path, uint64_t titleId) { return cemod::Look(_utf8ToPath(path), titleId).error; };
			std::string root = _pathToUtf8(ActiveSettings::GetUserDataPath());
			while (root.size() > 1 && root.back() == '/')
				root.pop_back();
			return ps5::mods::Store(root, std::move(files));
		}

		// What the Mods page says about a .cemod mod.
		std::string PackageNote(const cemod::Info& info, bool on, bool allowed, const std::string& path)
		{
			if (!info.error.empty())
				return "This mod cannot be used: " + info.error + ".";
			std::string note = info.name + (info.version.empty() ? "" : " " + info.version) + (info.author.empty() ? "" : " by " + info.author) + ". ";
			if (!on)
				note += allowed ? "Allowed." : "It is off until you allow what it asks for.";
			else if (!allowed)
				note += "It changed since you allowed it, or was never allowed: it is not started.";
			else
				note += "Allowed.";
			for (const auto& result : cemuextend_hle::CemodResults())
				if (_pathToUtf8(result.path) == path)
					note += " At the last start: " + result.message + ".";
			return note;
		}

		class ModServices final : public ps5::ui::IMods
		{
		public:
			std::vector<ps5::ui::ModRow> List(uint64_t titleId) override
			{
				StopNotes();
				std::vector<ps5::ui::ModRow> rows;
				for (const ps5::mods::Mod& mod : Store().List(titleId))
					rows.push_back({mod.name, mod.enabled, mod.package});
				m_notesCancel.store(false);
				m_notesDone.store(false);
				m_notes = std::thread([this, titleId] {
					const ps5::mods::Store store = Store();
					m_noteLines = store.Describe(titleId, m_notesCancel);
					m_infos.clear();
					m_answers = cemod::ReadAnswers(store.Answers(titleId));
					const std::vector<ps5::mods::Mod> mods = store.List(titleId);
					for (size_t i = 0; i < mods.size() && i < m_noteLines.size() && !m_notesCancel.load(); ++i)
						if (mods[i].package)
						{
							const cemod::Info& info = m_infos[mods[i].name] = cemod::Look(_utf8ToPath(mods[i].path), titleId);
							m_noteLines[i] = PackageNote(info, mods[i].enabled, cemod::Allowed(m_answers, info), mods[i].path);
						}
					m_notesDone.store(true);
				});
				return rows;
			}
			bool Notes(uint64_t, std::vector<std::string>& out) override
			{
				if (!m_notesDone.load())
					return false;
				StopNotes();
				out = m_noteLines;
				return true;
			}
			// m_infos and m_answers belong to the notes' thread until Notes has joined it
			bool Request(uint64_t, const std::string& name, ps5::ui::ModRequest& out) override
			{
				const auto it = m_infos.find(name);
				if (m_notes.joinable() || it == m_infos.end())
					return false;
				const cemod::Info& info = it->second;
				out = {};
				out.error = info.error;
				out.name = info.name;
				out.about = std::string(info.plugin ? "A Wii U plugin" : info.isolated ? "A mod with memory of its own" : "A mod that runs inside the game") +
							(info.version.empty() ? "" : ", version " + info.version) + (info.author.empty() ? "" : ", by " + info.author);
				out.description = info.description;
				for (const cemod::Ask ask : cemod::Asks(info.asks))
				{
					std::string text = cemod::AskText(ask);
					if (ask == cemod::AskMemory && info.extraMemory)
						text += ": " + std::to_string(info.extraMemory >> 20) + " MB";
					if (ask == cemod::AskModules)
						for (size_t i = 0; i < info.modules.size(); ++i)
							text += (i ? ", " : ": ") + info.modules[i];
					out.asks.push_back(std::move(text));
				}
				if (out.asks.empty())
					out.asks.push_back("Nothing but to run");
				out.allowed = cemod::Allowed(m_answers, info);
				return true;
			}
			bool Allow(uint64_t titleId, const std::string& name, std::string& error) override
			{
				const auto it = m_infos.find(name);
				if (m_notes.joinable() || it == m_infos.end() || !it->second.error.empty())
				{
					error = "This mod is not there any more.";
					return false;
				}
				ps5::mods::Store store = Store();
				std::vector<cemod::Answer> answers = cemod::ReadAnswers(store.Answers(titleId));
				cemod::Allow(answers, it->second);
				const bool ok = store.SaveAnswers(titleId, cemod::WriteAnswers(answers), error);
				ps5::bootlog::Line("mods: %016llx: %s is allowed what it asks for (%08x, SHA-256 %s)%s", static_cast<unsigned long long>(titleId), name.c_str(), it->second.asks,
								   it->second.digest.c_str(), ok ? "" : " (NOT saved)");
				return ok;
			}
			bool SetEnabled(uint64_t titleId, const std::string& name, bool on, std::string& error) override
			{
				const bool ok = Store().SetEnabled(titleId, name, on, error);
				ps5::bootlog::Line("mods: %016llx: %s is %s%s", static_cast<unsigned long long>(titleId), name.c_str(), on ? "on" : "off", ok ? "" : " (NOT saved)");
				return ok;
			}
			bool Move(uint64_t titleId, const std::string& name, int by, std::string& error) override { return Store().Move(titleId, name, by, error); }
			void Add(uint64_t titleId, const std::string& source) override
			{
				Begin(ps5::ui::ModWork::Stage::Adding);
				m_thread = std::thread([this, titleId, source] {
					const auto start = std::chrono::steady_clock::now();
					const ps5::mods::AddResult result = Store().Add(titleId, source, m_progress, m_cancel);
					ps5::bootlog::Line("mods: %016llx: %s: %s (%zu files, %.1f MB, %.1f s)", static_cast<unsigned long long>(titleId), source.c_str(), result.message.c_str(),
									   result.files, double(result.bytes) / double(1 << 20), std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
					End(result.ok, result.message, result.packs);
				});
			}
			void Delete(uint64_t titleId, const std::string& name) override
			{
				Begin(ps5::ui::ModWork::Stage::Deleting);
				m_thread = std::thread([this, titleId, name] {
					std::string error;
					const bool ok = Store().Delete(titleId, name, error);
					ps5::bootlog::Line("mods: %016llx: %s %s", static_cast<unsigned long long>(titleId), name.c_str(), ok ? "deleted" : "could NOT be deleted");
					End(ok, error, false);
				});
			}
			void CancelWork() override { m_cancel.store(true); }
			ps5::ui::ModWork PollWork() override
			{
				ps5::ui::ModWork work;
				bool packs = false;
				{
					std::lock_guard lock(m_mutex);
					m_work.progress = m_progress.load();
					work = m_work;
					if (work.stage != ps5::ui::ModWork::Stage::Done && work.stage != ps5::ui::ModWork::Stage::Failed)
						return work;
					packs = m_packs;
					m_work = {};
				}
				m_thread.join();
				if (packs)
					ReloadGraphicPacks("a community patch was added");
				return work;
			}
			void Stop()
			{
				StopNotes();
				m_cancel.store(true);
				if (m_thread.joinable())
					m_thread.join();
				std::lock_guard lock(m_mutex);
				m_work = {};
			}

		private:
			void StopNotes()
			{
				m_notesCancel.store(true);
				if (m_notes.joinable())
					m_notes.join();
			}
			void Begin(ps5::ui::ModWork::Stage stage)
			{
				Stop();
				m_cancel.store(false);
				m_progress.store(0.f);
				std::lock_guard lock(m_mutex);
				m_work.stage = stage;
			}
			void End(bool ok, const std::string& message, bool packs)
			{
				std::lock_guard lock(m_mutex);
				m_work.stage = ok ? ps5::ui::ModWork::Stage::Done : ps5::ui::ModWork::Stage::Failed;
				m_work.message = message;
				m_packs = packs;
			}

			std::thread m_thread, m_notes;
			std::atomic<bool> m_cancel{false}, m_notesCancel{false}, m_notesDone{false};
			std::atomic<float> m_progress{0.f};
			std::mutex m_mutex; // m_work, m_packs
			ps5::ui::ModWork m_work;
			bool m_packs = false;
			std::vector<std::string> m_noteLines;
			std::map<std::string, cemod::Info> m_infos; // the .cemod mods, by name
			std::vector<cemod::Answer> m_answers;
		};

		ModServices& Services()
		{
			static ModServices* const services = new ModServices; // the process ends without destructors
			return *services;
		}
		size_t s_active = 0;
	}

	ps5::mods::Files ConsoleFiles()
	{
		ps5::mods::Files files = ps5::mods::HostFiles();
		files.list = [](const std::string& path, std::vector<ps5::mods::FileEntry>& out) {
			std::vector<ps5::vfs::Entry> entries;
			std::error_code ec;
			if (!ps5::vfs::ListFolder(_utf8ToPath(path), entries, ec))
				return false;
			for (const ps5::vfs::Entry& e : entries)
				out.push_back({e.name, e.isDirectory, e.size});
			return true;
		};
		files.open = [host = files.open](const std::string& path) -> std::unique_ptr<ps5::mods::Reader> {
			if (!ps5::vfs::IsVirtual(_utf8ToPath(path)))
				return host(path);
			auto file = ps5vfs_open_reader(path.c_str());
			if (!file)
				return nullptr;
			return std::make_unique<ShareReader>(std::move(file));
		};
		files.write = ps5::writehelper::Write; // a mod can be larger than what the console lets a title write at speed
		files.replace = [](const std::string& from, const std::string& to) {
			std::error_code ec;
			return ps5::vfs::ReplaceFile(_utf8ToPath(from), _utf8ToPath(to), ec);
		};
		files.free = ps5::storage::DataFolder::FreeBytes;
		return files;
	}

	ps5::ui::IMods& Mods() { return Services(); }
	size_t ActiveMods()
	{
		const auto programs = cemuextend_hle::CemodResults();
		return s_active + static_cast<size_t>(std::ranges::count_if(programs, [](const auto& mod) { return mod.runs; }));
	}
	void StopModWork() { Services().Stop(); }
}

// Cafe/CafeSystem.cpp's PS5 hunk: before the game's executable is read. GraphicPack2::Reset takes them out
// again with the packs' files when the title ends.
void CemuPS5_AddMods(uint64 titleId)
{
	using namespace ps5::frontend;
	const ps5::mods::Store store = Store();
	const std::vector<ps5::mods::Mod> mods = store.List(titleId);
	s_active = 0;
	sint32 priority = kPriority;
	for (const ps5::mods::Mod& mod : mods)
	{
		if (!mod.enabled || mod.package)
			continue;
		const std::vector<ps5::mods::ModFile> files = store.Contents(mod);
		uint64 bytes = 0;
		if (!files.empty())
			fscDeviceRedirect_map();
		for (const ps5::mods::ModFile& file : files)
		{
			using Part = ps5::mods::ModFile::Part;
			const std::string base = file.part == Part::Content ? "/vol/content/"
									 : file.part == Part::Aoc	? fmt::format("/vol/aoc{:016x}/", (titleId & 0xFFFFFFFFULL) | 0x0005000c00000000ULL)
																: CafeSystem::GetInternalVirtualCodeFolder();
			fscDeviceRedirect_add(base + file.name, file.size, _utf8ToPath(file.path), priority);
			bytes += file.size;
		}
		--priority; // the first in the list wins
		++s_active;
		ps5::bootlog::Line("mods: %s: %zu files, %.1f MB (%s)", mod.name.c_str(), files.size(), double(bytes) / double(1 << 20), mod.path.c_str());
	}
	if (!mods.empty())
		ps5::bootlog::Line("mods: %zu for this game, %zu with files on", mods.size(), s_active);
}

// Cafe/CafeSystem.cpp's PS5 hunk, before a title's memory is mapped: the .cemod mods that are on and that the player
// allowed. With none, nothing of them is set up. That an allowed one does not start never stops the game.
void CemuPS5_SelectCemods(uint64 titleId)
{
	using namespace ps5::frontend;
	const ps5::mods::Store store = Store();
	std::vector<cemuextend_hle::CemodToRun> run;
	std::vector<cemod::Answer> answers;
	bool answersRead = false;
	for (const ps5::mods::Mod& mod : store.List(titleId))
	{
		if (!mod.enabled || !mod.package)
			continue;
		if (!std::exchange(answersRead, true))
			answers = cemod::ReadAnswers(store.Answers(titleId));
		const cemod::Info info = cemod::Look(_utf8ToPath(mod.path), titleId);
		if (!info.error.empty())
			ps5::bootlog::Line("cemod: %s: not started: %s", mod.name.c_str(), info.error.c_str());
		else if (!cemod::Allowed(answers, info))
			ps5::bootlog::Line("cemod: %s: not started: not allowed as it is now (asks %08x, SHA-256 %s); the Mods page asks", mod.name.c_str(), info.asks, info.digest.c_str());
		else
		{
			ps5::bootlog::Line("cemod: %s: %s %s, %s, asks %08x, %s", mod.name.c_str(), info.modId.c_str(), info.version.c_str(),
							   info.plugin ? "a WUPS plugin" : info.isolated ? "isolated" : "trusted ELF", info.asks, info.isSigned ? "signed" : "not signed");
			run.push_back({_utf8ToPath(mod.path), info.modId, info.digest, info.asks, info.extraMemory});
		}
	}
	cemuextend_hle::SelectCemods(titleId, std::move(run));
}
