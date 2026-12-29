// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Save States page. See StatesPage.h.
#include "ui/StatesPage.h"

#include "ui/Icons.h"
#include "ui/WiiUInGame.h"

#include <algorithm>
#include <utility>

namespace ps5::ui
{
	void StatesUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_states)
			return;
		m_open = true;
		m_titleId = titleId;
		m_gameName = gameName;
		m_message.clear();
		m_start = -1;
		m_focus = 0;
		Reload();
		FocusFirst();
	}

	void StatesUI::FocusFirst()
	{
		const auto first = std::ranges::find_if(m_slots, [](const StateSlot& slot) { return slot.used; });
		m_focus = first == m_slots.end() ? 0 : static_cast<int>(first - m_slots.begin());
	}

	void StatesUI::Reload()
	{
		m_asked = false;
		m_items = m_states->List(m_titleId);
		m_items.resize(kStateSlots);
		m_slots.clear();
		for (const IStates::Item& item : m_items)
			m_slots.push_back(item.slot);
		m_reading = m_states->Reading();
		m_missing = m_states->Missing();
		m_space = m_states->Space(m_titleId);
	}

	bool StatesUI::Usable() const
	{
		const StateSlot& slot = m_slots[static_cast<size_t>(m_focus)];
		return slot.used && slot.usable;
	}

	int StatesUI::TakeStart()
	{
		return std::exchange(m_start, -1);
	}

	void StatesUI::Input(const NavFrame& in)
	{
		if (!m_open)
			return;
		if (in.Pressed(kCircle))
		{
			m_open = false;
			return;
		}
		if (m_reading)
		{
			if (m_states->Reading())
				return;
			Reload();
			FocusFirst();
			return;
		}
		const int from = m_focus;
		m_focus = MoveStateFocus(in, m_focus);
		if (m_focus != from)
			m_asked = false;
		else if (in.Pressed(kCross) && Usable())
		{
			m_start = m_focus;
			m_open = false;
			return;
		}
		else if (in.Pressed(kTriangle) && m_slots[static_cast<size_t>(m_focus)].used)
		{
			if (!std::exchange(m_asked, true))
			{
				m_message.clear();
				return;
			}
			const std::string why = m_states->Delete(m_titleId, m_focus);
			Reload();
			m_message = why.empty() ? "" : "Not deleted: " + why + ".";
			return;
		}
		else if (in.pressed)
			m_asked = false;
		if (in.pressed)
			m_message.clear();
	}

	void StatesUI::Upload(TextureQueue& queue, ITextureHost& host)
	{
		if (!m_open)
			return Release(queue);
		m_textures.resize(m_items.size());
		for (size_t i = 0; i < m_items.size(); ++i)
		{
			if (m_items[i].picture.Empty() && !m_slots[i].texture.Valid())
			{
				queue.Release(std::exchange(m_textures[i], Texture())); // the state is gone
				continue;
			}
			if (m_items[i].picture.Empty() || !queue.CanUpload())
				continue;
			queue.Release(m_textures[i]);
			m_textures[i] = m_slots[i].texture = queue.Upload(host, m_items[i].picture);
			m_items[i].picture.Clear();
		}
	}

	void StatesUI::Release(TextureQueue& queue)
	{
		for (const Texture& texture : m_textures)
			queue.Release(texture);
		m_textures.clear();
		for (StateSlot& slot : m_slots)
			slot.texture = Texture();
	}

	void StatesUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		widget::PageBackground(ctx);
		widget::PageTitle(ctx, Icon::Clock, "Save States");
		const float up = -theme.shiftY;
		DrawStateSlots(ctx, up, m_slots.data(), m_focus, m_gameName, m_space, [&](const Rect& r, int i) { ctx.Point(r, &m_focus, i); });
		const StateSlot& slot = m_slots[static_cast<size_t>(m_focus)];
		const bool any = std::ranges::any_of(m_slots, [](const StateSlot& each) { return each.used; });
		const std::string missing = "The folder for save states is not there: " + m_missing + ". Connect its drive or network share, or choose another place in Settings \xE2\x80\xBA Folders.";
		const char* help = !m_message.empty() ? m_message.c_str()
						   : m_asked		  ? "Press " UI_TRIANGLE " again to delete this save state."
						   : slot.used && !slot.usable ? "Another version of Cemu PS5 made this save state. It cannot be loaded."
						   : m_reading ? "Reading the save states\xE2\x80\xA6"
						   : !m_missing.empty() ? missing.c_str()
						   : any ? "The game starts where it was saved, with the Community Patches it was saved with."
								 : "This game has no save states yet. Make one while you play: In-Game Menu > Save States.";
		kit::TextWrapped(ctx.dl, ctx.F(Weight::Regular, 26.f), ctx.S(26.f), ctx.P(294.f, 858.f + up), ctx.S(1332.f), m_asked ? theme.colours.accentText : theme.colours.textSecondary, help);
	}

	void StatesUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		if (Usable())
			hint(Glyph::Cross, "Start From Here");
		if (m_slots[static_cast<size_t>(m_focus)].used)
			hint(Glyph::Triangle, "Delete");
		hint(Glyph::Circle, "Back");
	}
}
