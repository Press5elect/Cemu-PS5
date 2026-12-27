// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IGameUpdates for the PC preview: the preview says where the download is.
#pragma once

#include "ui/UpdatePage.h"

namespace ps5::preview
{
	class FakeUpdates final : public ps5::ui::IGameUpdates
	{
	public:
		void Check(uint64_t) override { ++checks; status = {}; }
		void Answer(bool yes) override { answer = yes ? 1 : 0; }
		void Cancel() override { ++cancels; }
		ps5::ui::UpdateStatus Poll() override { return status; }

		ps5::ui::UpdateStatus status;
		int checks = 0, cancels = 0, answer = -1;
	};
}
