// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's DualSense controllers in Cemu's input system. See PS5PadControllerProvider.h.

#include "input/api/PS5Pad/PS5PadControllerProvider.h"
#include "input/api/PS5Pad/PS5PadController.h"

#include "platform/ps5/input/PadSource.h"

std::vector<std::shared_ptr<ControllerBase>> PS5PadControllerProvider::get_controllers()
{
	std::vector<std::shared_ptr<ControllerBase>> result;
	ps5::input::IPadSource* source = ps5::input::PadSource();
	if (!source)
		return result;
	for (int slot = 0; slot < ps5::input::IPadSource::kSlots; ++slot)
	{
		ps5::input::PadFrame frame;
		if (source->Frame(slot, frame) && frame.connected)
			result.emplace_back(std::make_shared<PS5PadController>(slot));
	}
	return result;
}
