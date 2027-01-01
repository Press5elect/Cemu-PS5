// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what online play needs, for the account page: the files of the player's own Wii U (otp.bin, seeprom.bin and the
// certificates of the MLC's 0005001b/10054000), an account linked to a PNID, and the Network Service chosen for it.
// The player picks one folder; the files are found in it and below it by their names, whatever the program that dumped them
// calls its folders. Nothing of this is in Cemu-PS5 or downloaded. Boot-log lines start with "online:" and hold no id, name or
// address of anyone.
#pragma once

#include "ui/Folders.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps5::frontend
{
	struct OnlineFilesFound
	{
		std::vector<uint8_t> otp, seeprom;
		struct Certificate
		{
			std::string name; // "ccerts/...": its place below the title's content folder
			std::vector<uint8_t> bytes;
		};
		std::vector<Certificate> certificates;
		std::vector<std::vector<uint8_t>> accounts; // account.dat files that are linked to an online account
		bool wrongOtp = false, wrongSeeprom = false, unlinkedAccount = false; // one was there and can't be used
		bool tooLarge = false; // the search ended before the folder did
	};
	// On any thread. `certificateNames`: the ones wanted. False when the folder cannot be read or `cancelled`.
	bool FindOnlineFiles(const std::filesystem::path& folder, const std::vector<std::string>& certificateNames, const std::atomic<bool>& cancelled, OnlineFilesFound& found);

	// The launcher's thread, with no title running.
	ps5::ui::OnlineRow Online();
	bool SetNetworkService(int service, std::string& error);
	std::vector<std::string> OnlineCertificateNames();
	// Puts what was found in place; the account file becomes the active account, which keeps its id and with it its saves. A
	// sentence for the screen; false when nothing was of use or could be written.
	bool TakeOnlineFiles(const OnlineFilesFound& found, const std::filesystem::path& copiedInList, std::string& message);
	// The files are looked at again: put in place by FTP, or by TakeOnlineFiles.
	void RecheckOnlineFiles();
}
