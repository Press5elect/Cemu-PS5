// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IStates for the PC preview: a game with three save states, one of them another version's.
#pragma once

#include "ui/StatesPage.h"

#include <cstdio>

namespace ps5::preview
{
	class FakeStates final : public ps5::ui::IStates
	{
	public:
		std::vector<Item> List(uint64_t) override
		{
			if (reading)
				return {};
			std::vector<Item> items(ps5::ui::kStateSlots);
			for (const auto& [slot, when, usable, red] : there)
			{
				Item& item = items[static_cast<size_t>(slot)];
				item.slot.used = true;
				item.slot.usable = usable;
				std::snprintf(item.slot.when, sizeof(item.slot.when), "%s", when);
				item.picture.width = 480;
				item.picture.height = 270;
				for (int y = 0; y < 270; ++y)
					for (int x = 0; x < 480; ++x)
						for (const int value : {red, 90 + y / 3, 210 - x / 4, 255})
							item.picture.rgba.push_back(static_cast<uint8_t>(value));
			}
			return items;
		}
		std::string Space(uint64_t) override { return there.empty() ? "" : "412.0 MB"; }
		std::string Delete(uint64_t, int slot) override
		{
			std::erase_if(there, [slot](const There& each) { return each.slot == slot; });
			return {};
		}

		bool reading = false; // from a share
		std::string missing;
		bool Reading() override { return reading; }
		std::string Missing() override { return missing; }

		struct There
		{
			int slot;
			const char* when;
			bool usable;
			int red;
		};
		std::vector<There> there{{0, "2026-12-29, 18:05", true, 60}, {1, "2026-12-28, 21:40", true, 130}, {3, "2026-12-20, 09:12", false, 90}};
	};
}
