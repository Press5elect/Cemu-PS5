// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the title's own updater (updates/TitleUpdate.h) for the launcher's System Updates: its set-up, its
// two HTTP requests, the check at the start and What's New. Boot-log lines start with "update:".
#pragma once

#include "ui/SystemUpdates.h"

namespace ps5::frontend
{
	// Before anything reads the title's files: an install that a power cut stopped is undone.
	void RecoverTitleUpdate(const char* titleFolder);
	void StartTitleUpdates(const char* titleFolder, const char* version);
	ps5::ui::ISystemUpdates& TitleUpdates();
	// The title closes: what runs is stopped.
	void StopTitleUpdates();
}
