// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad's page's work (ui/PhonePad.h's IPhonePad): the setting and the key in the launcher's config,
// and the server (phone/PhoneGamePad.h) as they say.
#pragma once

#include "ui/PhonePad.h"

namespace ps5::frontend
{
	// Main thread only.
	ps5::ui::IPhonePad& PhonePad();
	// The launcher starts: the server too, when the setting is on.
	void StartPhonePad();
}
