// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's DualSense controllers in Cemu's input system (InputAPI::PS5Pad): one
// controller a player slot (the user who started the title is player 1), read from the pad source
// (src/platform/ps5/input/PadSource.h: the console's pad hub; a stand-in in the host test).
#pragma once

#include "input/api/ControllerProvider.h"

#ifndef HAS_PS5PAD
#define HAS_PS5PAD 1
#endif

class PS5PadControllerProvider : public ControllerProviderBase
{
public:
	inline static InputAPI::Type kAPIType = InputAPI::PS5Pad;
	InputAPI::Type api() const override { return kAPIType; }

	std::vector<std::shared_ptr<ControllerBase>> get_controllers() override;
};
