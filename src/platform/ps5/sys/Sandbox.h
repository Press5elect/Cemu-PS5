// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - leaving the sandbox, always: the network shares' file and the downloads need it as much as the
// drives (/mnt/usbN, /mnt/extN) and USB devices do. A title sees only
// its own /app0 and /download0 until it asks the payload loader to widen its file system (ps5/elevation).
// This must run first in main(), on the one thread, before any worker exists (the credential edit is
// not safe once a thread could be opening a file). The result is kept for the boot log.
// A safety file forbids it. "Search USB Drives" only says whether the drives are searched for games.
//
// Afterwards /app0 is gone (the process's root is the console's): the title folder is looked for where
// the title can be installed, the one holding the eboot.bin that runs first (OGBox's ps5_sandbox.cpp,
// after Crux2's FindTitleFolder).
#pragma once

#include <string>
#include <vector>

namespace ps5::sys
{
	struct SandboxResult
	{
		bool usbWanted = false;     // the "Search USB Drives" setting (raw-read before the config system)
		bool elevationTried = false;
		bool elevated = false;      // the title left its sandbox (ok or ok_unbalanced)
		bool unbalanced = false;    // the old reference-counting way (OGBox note)
		int attempts = 0;           // connect tries to the payload loader
		std::string statusText;     // one line for the boot log
		std::vector<std::string> steps;  // what the client did, in order (ps5/elevation StepFn)
		std::vector<std::string> drives; // the /mnt drives found afterwards
	};

	// The running eboot.bin as /app0 shows it before leaving the sandbox, to tell its folder from another
	// copy afterwards (a copy left in /data/homebrew, the title run from a USB drive). OGBox's Eboot.
	struct EbootIdentity
	{
		bool known = false;
		unsigned long long inode = 0;
		long long bytes = 0;
		long long mtime = 0;
	};
	EbootIdentity EbootOf(const char* titleFolder);

	// The text of <name>...</name> in settings.xml, read without the config system (which must not run before
	// the elevation, as it may open files). "" when there is none.
	std::string RawSetting(const std::string& settingsPath, const char* name);

	// Run the elevation once. helperDir holds sandbox-elevator.elf (the title folder). The settings
	// path is read raw for "Search USB Drives" (its state changes nothing here but what UsbGameFolders
	// gives); a safety file in dataDir forbids the elevation.
	SandboxResult LeaveSandbox(const char* helperDir, const char* configDir, const char* dataDir);

	// After a granted elevation: the title folder under the name that reaches it now (the first candidate
	// holding the eboot.bin that runs, else the first title folder), written to `out`; false when none is
	// there. `note` gets a line for the boot log either way.
	bool FindTitleFolderOutside(const EbootIdentity& running, char* out, size_t size, std::string& note);

	// A drive found under /mnt after the elevation.
	struct Drive
	{
		std::string root;   // "/mnt/usb0", "/mnt/ext1"
		std::string label;  // "USB Drive 1", "Internal Storage", "M.2 Storage"
		bool removable = false; // a USB drive (searched for game folders); ext0/ext1 only through Game Paths
	};
	// The drives found (empty until LeaveSandbox has run, and when not elevated).
	const std::vector<Drive>& Drives();

	// The folder names a USB drive's top is searched for (compared without regard to case), as Crux2
	// searches a drive's top for its own names instead of the whole drive (ps5_platform.cpp FindGameFolders).
	const std::vector<std::string>& UsbGameFolderNames();
	// The game folders on the USB drives (none with Search USB Drives off): each removable drive's top-level folders with one of those names.
	// `lines` (when given) gets a line per drive for the boot log.
	std::vector<std::string> UsbGameFolders(std::vector<std::string>* lines = nullptr);
}
