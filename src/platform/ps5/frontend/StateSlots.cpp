// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's save states in slots. See StateSlots.h.

#include "frontend/StateSlots.h"

#include "diag/bootlog.h"
#include "frontend/ModServices.h" // ConsoleFiles
#include "ui/Library.h"

#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/SaveState/SaveState.h"
#include "config/ActiveSettings.h"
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
	}

	StateSlots::StateSlots(uint64_t titleId, TakePicture picture) : m_titleId(titleId), m_picture(std::move(picture)) {}

	void StateSlots::Wait()
	{
		if (m_thread.joinable())
			m_thread.join();
	}

	StateSlots::~StateSlots()
	{
		Wait();
		std::lock_guard lock(s_mutex);
		for (auto& [key, picture] : s_pictures)
			picture.wanted = false;
	}

	std::string StateSlots::File(int slot) const
	{
		return _pathToUtf8(ActiveSettings::GetUserDataPath("saveStates/{:016x}/slot{}.state", m_titleId, slot + 1));
	}

	StateSlot StateSlots::Look(int slot) const
	{
		StateSlot found;
		const auto info = SaveState::Describe(_utf8ToPath(File(slot)));
		if (!info)
			return found;
		found.used = true;
		found.usable = info->thisBuild;
		std::snprintf(found.when, sizeof(found.when), "%s", When(info->time).c_str());
		ps5::ui::FormatBytes(info->size, found.size, sizeof(found.size));
		if (info->width > 0 && info->height > 0)
		{
			std::lock_guard lock(s_mutex);
			found.picture = ++s_last;
			s_pictures[found.picture] = {info->picture, info->width, info->height};
		}
		return found;
	}

	const std::vector<StateSlot>& StateSlots::Slots()
	{
		if (!m_read)
		{
			m_read = true;
			for (int i = 0; i < ps5::ui::kStateSlots; ++i)
				m_slots.push_back(Look(i));
		}
		return m_slots;
	}

	void StateSlots::Start(StateAction action, int slot)
	{
		if (m_slot >= 0 || slot < 0 || slot >= ps5::ui::kStateSlots)
			return;
		(void)Slots();
		m_action = action;
		m_slot = slot;
		m_why.clear();
		m_over.store(false);
		ps5::bootlog::Line("states: %s, slot %d", Name(action), slot + 1);
		m_thread = std::thread([this, file = File(slot), action] {
			const fs::path path = _utf8ToPath(file);
			if (action == StateAction::Load)
				m_why = SaveState::Load(path);
			else if (action == StateAction::Delete)
			{
				std::error_code ec;
				if (!fs::remove(path, ec) || ec)
					m_why = "the file could not be deleted";
			}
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
				const ps5::mods::Files files = ConsoleFiles();
				SaveState::Storage storage;
				storage.write = files.write;
				storage.replace = [&files](const fs::path& from, const fs::path& to) { return files.replace(_pathToUtf8(from), _pathToUtf8(to)); };
				storage.free = [&files](const fs::path& folder, uint64& bytes) {
					uint64_t free = 0;
					const bool known = files.free(_pathToUtf8(folder), free);
					bytes = free;
					return known;
				};
				m_why = SaveState::Save(path, 5000, std::move(info), storage);
			}
			m_over.store(true);
		});
	}

	bool StateSlots::Done(std::string& says, bool& loaded)
	{
		if (m_slot < 0 || !m_over.load())
			return false;
		Wait();
		const std::string slot = "Slot " + std::to_string(m_slot + 1);
		loaded = m_action == StateAction::Load && m_why.empty();
		if (m_action != StateAction::Load)
		{
			{
				std::lock_guard lock(s_mutex);
				if (const auto old = s_pictures.find(m_slots[m_slot].picture); old != s_pictures.end())
					old->second.wanted = false;
			}
			m_slots[m_slot] = Look(m_slot);
		}
		if (m_why.empty())
			says = slot + (m_action == StateAction::Save ? " saved." : m_action == StateAction::Load ? " loaded." : " deleted.");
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
