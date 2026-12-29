// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where the save states are kept (Settings > Folders > Save State Folder): with Cemu's data, or in a folder
// of their own on the console, the M.2 drive, a USB drive or a network share. In it is saveStates/<title ID>/.
// Another folder chosen: the states are copied there, and deleted here once all of them are there; on one drive they
// are only renamed. A state that cannot go along (the folder has states of that game already) stays where it is.
// Boot-log lines start with "states:".
#pragma once

#include "Cafe/SaveState/SaveState.h"
#include "ui/Folders.h"

#include <string>
#include <vector>

namespace ps5::frontend
{
	std::string StateRoot();		  // the folder the games' folders are in
	std::string MissingStateFolder(); // the one chosen when its drive or share is not there now, else ""
	bool StatesSlow();				  // it is on a network share: looked into on a thread, never on the main one

	SaveState::Storage ConsoleStorage(); // files written as the console wants them

	// Settings > Folders > Save State Folder, on the launcher's thread.
	std::vector<ps5::ui::DataPlace> StatePlaces();
	bool ChooseStateFolder(const std::string& path, std::string& error); // "": with Cemu's data
	ps5::ui::DataFolderStatus PollStateFolder();
	void CancelStateFolder();
	void DataFolderChanged(); // the data is now where the states are: they belong to it again
}
