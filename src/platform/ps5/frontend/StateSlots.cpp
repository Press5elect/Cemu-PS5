// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's save states in slots. See StateSlots.h.

#include "frontend/StateSlots.h"

#include "diag/bootlog.h"
#include "frontend/StateFolder.h"
#include "ui/Library.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/SaveState/SaveState.h"
#include "util/helpers/helpers.h" // _pathToUtf8

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::StateAction;
		using ps5::ui::StateSlot;
		constexpr int kPictureWidth = 480;

		// The slots' pictures, by a number that no two have. The main thread puts them in, the GPU thread makes textures of them.
		struct Picture
		{
			std::vector<uint8> rgb;
			int width = 0, height = 0;
			ImTextureID texture = nullptr;
			bool wanted = true; // a slot has it
		};
		std::mutex s_mutex;
		std::map<uint32_t, Picture> s_pictures;
		uint32_t s_last = 0;

		const char* Name(StateAction action)
		{
			return action == StateAction::Save ? "save" : action == StateAction::Load ? "load" : "delete";
		}

		std::string When(uint64_t seconds)
		{
			const std::time_t time = static_cast<std::time_t>(seconds);
			std::tm local{};
			if (!seconds || !localtime_r(&time, &local))
				return {};
			char date[32], text[64];
			ps5::ui::FormatDate({static_cast<uint16_t>(local.tm_year + 1900), static_cast<uint8_t>(local.tm_mon + 1), static_cast<uint8_t>(local.tm_mday)}, date, sizeof(date));
			std::snprintf(text, sizeof(text), "%s, %02d:%02d", date, local.tm_hour, local.tm_min);
			return text;
		}

		StateSlot SlotOf(const SaveState::Info& info)
		{
			StateSlot slot;
			slot.used = true;
			slot.usable = info.thisBuild;
			slot.restarts = info.thisBuild && SaveState::OtherPatches(info);
			std::snprintf(slot.when, sizeof(slot.when), "%s", When(info.time).c_str());
			return slot;
		}

		// The launcher's page. States on a network share are read on a thread: List has nothing until Reading is over.
		class LauncherStates final : public ps5::ui::IStates
		{
		public:
			~LauncherStates() override
			{
				if (m_thread.joinable())
					m_thread.join();
			}
			std::vector<Item> List(uint64_t titleId) override
			{
				if (!StatesSlow())
				{
					m_space = StateSlots::SpaceOf(titleId);
					return Read(titleId);
				}
				if (m_thread.joinable())
				{
					const bool these = m_over.load() && m_titleId == titleId;
					m_thread.join(); // another game's: the page was left before they were read
					if (these)
						return std::move(m_items);
				}
				m_titleId = titleId;
				m_over = false;
				m_space.clear();
				m_thread = std::thread([this, titleId] {
					m_items = Read(titleId);
					m_space = StateSlots::SpaceOf(titleId);
					m_over = true;
				});
				return {};
			}
			bool Reading() override { return m_thread.joinable() && !m_over.load(); }
			std::string Missing() override { return MissingStateFolder(); }
			std::string Space(uint64_t) override { return Reading() ? std::string() : m_space; }
			std::string Delete(uint64_t titleId, int slot) override
			{
				const std::string why = SaveState::Delete(_utf8ToPath(StateSlots::File(titleId, slot)));
				ps5::bootlog::Line("states: %016llx, slot %d deleted%s%s", static_cast<unsigned long long>(titleId), slot + 1, why.empty() ? "" : ": NO, ", why.c_str());
				return why;
			}

		private:
			static std::vector<Item> Read(uint64_t titleId)
			{
				std::vector<Item> items(ps5::ui::kStateSlots);
				for (int i = 0; i < ps5::ui::kStateSlots; ++i)
				{
					const auto info = SaveState::Describe(_utf8ToPath(StateSlots::File(titleId, i)));
					if (!info)
						continue;
					Item& item = items[static_cast<size_t>(i)];
					item.slot = SlotOf(*info);
					item.picture.width = info->width;
					item.picture.height = info->height;
					item.picture.rgba.reserve(info->picture.size() / 3 * 4);
					for (size_t at = 0; at < info->picture.size(); ++at)
					{
						item.picture.rgba.push_back(info->picture[at]);
						if (at % 3 == 2)
							item.picture.rgba.push_back(255);
					}
				}
				return items;
			}

			uint64_t m_titleId = 0;
			std::vector<Item> m_items; // the thread's, until m_over
			std::string m_space;	   // the same
			std::thread m_thread;
			std::atomic<bool> m_over{false};
		};
	}

	std::string StateStart::Begin(uint64_t titleId, int slot)
	{
		m_file = StateSlots::File(titleId, slot);
		const auto info = SaveState::Describe(_utf8ToPath(m_file));
		std::string why = !info ? "it is not there" : !info->thisBuild ? "it is from another version of Cemu PS5" : GraphicPack2::ps5UseChoices(titleId, info->patches);
		if (!why.empty())
			return why;
		m_begun = m_waits = true;
		SaveState::HoldNextTitle();
		ps5::bootlog::Line("states: the game starts from slot %d, with the %zu Community Patches it was made with", slot + 1, info->patches.size());
		return {};
	}

	bool StateStart::Waits()
	{
		if (!m_waits)
			return false;
		if (!m_thread.joinable() && SaveState::TitleWaits())
			m_thread = std::thread([this] {
				m_why = SaveState::Load(_utf8ToPath(m_file));
				m_over = true;
			});
		if (!m_over)
			return true;
		Join();
		m_waits = false;
		ps5::bootlog::Line("states: %s%s", m_why.empty() ? "loaded, the game goes on from it" : "NOT loaded, the game starts from the beginning: ", m_why.c_str());
		CafeSystem::ResumeTitle();
		return false;
	}

	void StateStart::Join()
	{
		if (m_thread.joinable())
			m_thread.join();
	}

	StateStart::~StateStart()
	{
		Join();
		if (!m_begun)
			return;
		SaveState::HoldNextTitle(false);
		GraphicPack2::ps5UseOwnChoices();
	}

	ps5::ui::IStates& States()
	{
		static LauncherStates states;
		return states;
	}

	StateSlots::StateSlots(uint64_t titleId, TakePicture picture) : m_titleId(titleId), m_picture(std::move(picture)) {}

	void StateSlots::Wait()
	{
		if (m_thread.joinable())
			m_thread.join();
		if (m_reader.joinable())
			m_reader.join();
	}

	StateSlots::~StateSlots()
	{
		Wait();
		std::lock_guard lock(s_mutex);
		for (auto& [key, picture] : s_pictures)
			picture.wanted = false;
	}

	std::string StateSlots::File(uint64_t titleId, int slot)
	{
		return fmt::format("{}/{:016x}/slot{}.state", StateRoot(), titleId, slot + 1);
	}

	std::string StateSlots::SpaceOf(uint64_t titleId)
	{
		const uint64 bytes = SaveState::SpaceOf(_utf8ToPath(File(titleId, 0)).parent_path());
		char text[24] = "";
		if (bytes)
			ps5::ui::FormatBytes(bytes, text, sizeof(text));
		return text;
	}

	StateSlot StateSlots::Look(uint64_t titleId, int slot)
	{
		const auto info = SaveState::Describe(_utf8ToPath(File(titleId, slot)));
		if (!info)
			return {};
		StateSlot found = SlotOf(*info);
		if (info->width > 0 && info->height > 0)
		{
			std::lock_guard lock(s_mutex);
			found.picture = ++s_last;
			s_pictures[found.picture] = {info->picture, info->width, info->height};
		}
		return found;
	}

	void StateSlots::Read()
	{
		m_found.clear();
		for (int i = 0; i < ps5::ui::kStateSlots; ++i)
			m_found.push_back(Look(m_titleId, i));
		m_foundSpace = SpaceOf(m_titleId);
		m_readOver = true;
	}

	const std::vector<StateSlot>& StateSlots::Slots()
	{
		if (!m_read)
		{
			m_read = true;
			m_slots.resize(ps5::ui::kStateSlots);
			m_reader = std::thread([this] { Read(); });
			if (!StatesSlow())
				m_reader.join();
		}
		if (m_readOver.exchange(false))
		{
			if (m_reader.joinable())
				m_reader.join();
			m_slots = std::move(m_found);
			m_space = std::move(m_foundSpace);
		}
		return m_slots;
	}

	const std::string& StateSlots::Space()
	{
		(void)Slots();
		return m_space;
	}

	void StateSlots::Start(StateAction action, int slot)
	{
		if (m_slot >= 0 || Reading() || slot < 0 || slot >= ps5::ui::kStateSlots)
			return;
		(void)Slots();
		m_action = action;
		m_slot = slot;
		m_why.clear();
		m_startAgain = false;
		m_over.store(false);
		ps5::bootlog::Line("states: %s, slot %d", Name(action), slot + 1);
		m_thread = std::thread([this, file = File(m_titleId, slot), action] {
			const fs::path path = _utf8ToPath(file);
			if (action == StateAction::Load)
			{
				if (const auto info = SaveState::Describe(path); info && info->thisBuild && SaveState::OtherPatches(*info))
				{
					m_why = GraphicPack2::ps5UseChoices(m_titleId, info->patches, true); // are they all there?
					m_startAgain = m_why.empty();
				}
				else
					m_why = SaveState::Load(path);
			}
			else if (action == StateAction::Delete)
				m_why = SaveState::Delete(path);
			else
			{
				SaveState::Info info;
				const ps5::ui::Image picture = m_picture ? m_picture() : ps5::ui::Image{};
				info.width = picture.width;
				info.height = picture.height;
				info.picture.reserve(static_cast<size_t>(info.width) * info.height * 3);
				for (size_t i = 0; i < picture.rgba.size(); ++i)
					if (i % 4 != 3)
						info.picture.push_back(picture.rgba[i]);
				if (const std::string missing = MissingStateFolder(); !missing.empty())
					m_why = "the folder for save states is not there: " + missing;
				else
					m_why = SaveState::Save(path, 5000, std::move(info), ConsoleStorage());
			}
			if (action != StateAction::Load)
			{
				m_changed = Look(m_titleId, m_slot);
				m_foundSpace = SpaceOf(m_titleId);
			}
			m_over.store(true);
		});
	}

	bool StateSlots::Done(std::string& says, ps5::ui::StateEnd& end)
	{
		if (m_slot < 0 || !m_over.load())
			return false;
		Wait();
		const std::string slot = "Slot " + std::to_string(m_slot + 1);
		end = m_action != StateAction::Load || !m_why.empty() ? ps5::ui::StateEnd::Stays : m_startAgain ? ps5::ui::StateEnd::StartAgain : ps5::ui::StateEnd::Loaded;
		if (m_action != StateAction::Load)
		{
			{
				std::lock_guard lock(s_mutex);
				if (const auto old = s_pictures.find(m_slots[m_slot].picture); old != s_pictures.end())
					old->second.wanted = false;
			}
			m_slots[m_slot] = m_changed;
			m_space = std::move(m_foundSpace);
		}
		if (m_why.empty())
			says = slot + (m_startAgain ? " was made with other Community Patches: the game starts again with them." : m_action == StateAction::Save ? " saved." : m_action == StateAction::Load ? " loaded." : " deleted.");
		else
			says = std::string(m_action == StateAction::Save ? "Not saved: " : m_action == StateAction::Load ? "Not loaded: " : "Not deleted: ") + m_why + ".";
		ps5::bootlog::Line("states: %s", says.c_str());
		m_slot = -1;
		return true;
	}

	void PrepareStatePictures(bool shown)
	{
		std::lock_guard lock(s_mutex);
		for (auto it = s_pictures.begin(); it != s_pictures.end();)
		{
			Picture& picture = it->second;
			if (picture.texture && (!shown || !picture.wanted))
			{
				g_renderer->DeleteTexture(picture.texture);
				picture.texture = nullptr;
			}
			else if (shown && picture.wanted && !picture.texture)
				picture.texture = g_renderer->GenerateTexture(picture.rgb, {picture.width, picture.height});
			it = picture.wanted ? std::next(it) : s_pictures.erase(it);
		}
	}

	void UseStatePictures(ps5::ui::InGameMenu::View& view)
	{
		std::lock_guard lock(s_mutex);
		for (StateSlot& slot : view.state)
			if (const auto it = s_pictures.find(slot.picture); it != s_pictures.end() && it->second.texture)
			{
				slot.texture.id = it->second.texture;
				slot.texture.width = it->second.width;
				slot.texture.height = it->second.height;
			}
	}

	void ForgetStatePictures()
	{
		std::lock_guard lock(s_mutex);
		s_pictures.clear();
	}

	ps5::ui::Image SmallPicture(const std::vector<uint8_t>& rgb, int width, int height)
	{
		ps5::ui::Image whole, small;
		if (width <= 0 || height <= 0 || rgb.size() < static_cast<size_t>(width) * height * 3)
			return small;
		whole.width = width;
		whole.height = height;
		whole.rgba.resize(static_cast<size_t>(width) * height * 4);
		for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n; ++i)
		{
			std::copy_n(rgb.begin() + static_cast<ptrdiff_t>(i * 3), 3, whole.rgba.begin() + static_cast<ptrdiff_t>(i * 4));
			whole.rgba[i * 4 + 3] = 255;
		}
		if (width <= kPictureWidth)
			return whole;
		ps5::ui::Resize(whole, kPictureWidth, std::max(1, static_cast<int>(static_cast<int64_t>(height) * kPictureWidth / width)), small);
		return small;
	}
}
