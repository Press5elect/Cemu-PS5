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
#include "config/ActiveSettings.h"

#include <atomic>
#include <chrono>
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
			std::string root = _pathToUtf8(ActiveSettings::GetUserDataPath());
			while (root.size() > 1 && root.back() == '/')
				root.pop_back();
			return ps5::mods::Store(root, std::move(files));
		}

		class ModServices final : public ps5::ui::IMods
		{
		public:
			std::vector<ps5::ui::ModRow> List(uint64_t titleId) override
			{
				StopNotes();
				std::vector<ps5::ui::ModRow> rows;
				for (const ps5::mods::Mod& mod : Store().List(titleId))
					rows.push_back({mod.name, mod.enabled});
				m_notesCancel.store(false);
				m_notesDone.store(false);
				m_notes = std::thread([this, titleId] {
					m_noteLines = Store().Describe(titleId, m_notesCancel);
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
		};

		ModServices& Services()
		{
			static ModServices* const services = new ModServices; // the process ends without destructors
			return *services;
		}
		size_t s_active = 0;
	}

	ps5::ui::IMods& Mods() { return Services(); }
	size_t ActiveMods() { return s_active; }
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
		if (!mod.enabled)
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
		ps5::bootlog::Line("mods: %zu for this game, %zu on", mods.size(), s_active);
}
