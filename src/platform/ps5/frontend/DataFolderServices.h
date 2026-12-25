// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the data folder (storage/DataFolder.h) with Cemu: read at the start, and changed from the
// launcher while no game runs. Cemu asks ActiveSettings for its paths each time it uses one, so a change
// takes effect at once: the MLC, the accounts, the title and save lists, the keys and the graphic packs are
// read again there, and the next renderer's driver keeps its shader cache there.
//
// Everything runs on the launcher's thread but the measuring and the move. Boot-log lines start with "data:".
#pragma once

#include "ui/Folders.h"

#include <string>
#include <vector>

namespace ps5::frontend
{
	// Before ActiveSettings::SetPaths: the data folder for this start.
	std::string DataFolderAtStart(const char* homeFolder);

	ps5::ui::DataFolderNow GetDataFolder();
	std::vector<ps5::ui::DataPlace> DataPlaces();
	bool CheckDataFolder(const std::string& path, std::string& error);
	void MoveDataFolder();
	void UseDataFolder();
	void CancelDataFolder();
	bool RetryDataFolder();
	void DataFolderForNow();
	// rescan: the game folders into Cemu's list and a refresh (FolderServices::RebuildScanPaths).
	ps5::ui::DataFolderStatus PollDataFolder(void (*rescan)());
}
