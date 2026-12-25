// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IPhonePad for the PC preview: an address no network has, and a phone the preview connects.
#pragma once

#include "ui/PhonePad.h"

namespace ps5::preview
{
	class FakePhonePad final : public ps5::ui::IPhonePad
	{
	public:
		ps5::ui::PhonePadInfo Info() override
		{
			if (!on)
				return {};
			return {true, network ? std::string("http://192.0.2.45:3312/#") + (keys % 2 ? "k3v9-preview-two" : "preview-key-only") : "",
					!network ? "The console is not connected to a network." : phone ? "A phone is connected." : "Waiting for a phone."};
		}
		void SetOn(bool value) override { on = value; }
		void NewKey() override { ++keys; }

		bool on = false, phone = false, network = true;
		int keys = 0;
	};
}
