// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - leaving the sandbox for USB drives (Sandbox.h). The raw-read of the setting and the
// safety-file check are Crux2's ReadWantsUSB; the elevation client and payload are ps5/elevation
// (Crux2's, with OGBox's reference-count fix and boot-log steps). The title folder found again afterwards
// is OGBox's (ps5/src/platform/ps5_sandbox.cpp, its Eboot and candidates); the drives' game folders are
// Crux2's (ps5/frontend/ps5_platform.cpp FindGameFolders and Drives).
#include "Sandbox.h"

#include "../../../../ps5/elevation/elevation.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <dirent.h>
#include <sys/stat.h>

namespace ps5::sys
{
	namespace
	{
		std::vector<Drive> s_drives;
		bool s_searchUsb = false; // the USB drives are searched for games

		bool Exists(const std::string& path)
		{
			struct stat st{};
			return ::stat(path.c_str(), &st) == 0;
		}

		bool IsTitleFolder(const std::string& folder)
		{
			return Exists(folder + "/eboot.bin") && Exists(folder + "/sce_sys/param.json");
		}

		// Search USB Drives: on, like Crux2, unless the settings say otherwise.
		bool ReadUsbSetting(const std::string& settingsPath)
		{
			const std::string value = RawSetting(settingsPath, "usb_drives");
			return !(value == "false" || value == "0");
		}

		void StepSink(void* ctx, const char* line)
		{
			static_cast<std::vector<std::string>*>(ctx)->emplace_back(line);
		}

		const char* StatusWord(elevation::Status s)
		{
			switch (s)
			{
			case elevation::Status::ok: return "granted (the title left its sandbox)";
			case elevation::Status::ok_unbalanced:
				return "granted the old way (the helper's own root was not the console's): each exit releases two references "
					   "on the root it never took, and enough of them bring the console down (OGBox's note)";
			case elevation::Status::unavailable: return "the helper could not be opened (not packaged, or no payload loader)";
			case elevation::Status::target_mismatch: return "the helper refused: it serves another title";
			case elevation::Status::transport_error: return "no answer: no payload loader (elfldr) runs, or the helper does not know this firmware (it knows 1.00 to 14.42)";
			case elevation::Status::prepare_failed: return "the credential clone failed";
			case elevation::Status::apply_failed: return "the change was refused and rolled back";
			case elevation::Status::rollback_failed: return "the change failed and could not be undone";
			default: return "the helper refused";
			}
		}

		bool SameName(const char* a, const std::string& b)
		{
			size_t i = 0;
			for (; a[i] && i < b.size(); ++i)
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
					return false;
			return a[i] == '\0' && i == b.size();
		}
	}

	std::string RawSetting(const std::string& settingsPath, const char* name)
	{
		FILE* f = std::fopen(settingsPath.c_str(), "rb");
		if (!f)
			return {};
		std::string text;
		char buf[4096];
		size_t got;
		while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0)
			text.append(buf, got);
		std::fclose(f);
		const std::string open = std::string("<") + name + ">";
		const size_t at = text.find(open);
		if (at == std::string::npos)
			return {};
		const size_t from = at + open.size();
		const size_t end = text.find('<', from);
		const std::string value = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
		const size_t first = value.find_first_not_of(" \t\r\n");
		return first == std::string::npos ? std::string() : value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
	}

	EbootIdentity EbootOf(const char* titleFolder)
	{
		EbootIdentity id;
		const std::string probe = std::string(titleFolder) + "/eboot.bin";
		struct stat st{};
		if (::stat(probe.c_str(), &st) == 0)
		{
			id.known = true;
			id.inode = static_cast<unsigned long long>(st.st_ino);
			id.bytes = static_cast<long long>(st.st_size);
			id.mtime = static_cast<long long>(st.st_mtime);
		}
		return id;
	}

	SandboxResult LeaveSandbox(const char* helperDir, const char* configDir, const char* dataDir)
	{
		SandboxResult result;
		s_drives.clear();
		s_searchUsb = false;

		const std::string settingsPath = std::string(configDir) + "/settings.xml";
		result.usbWanted = ReadUsbSetting(settingsPath);

		// Safety files: a console that goes down without USB can be brought back with either of these.
		const std::string usbOff = std::string(dataDir) + "/usb-off.txt";
		const std::string elevOff = std::string(dataDir) + "/elevation-off.txt";
		if (Exists(usbOff) || Exists(elevOff))
		{
			result.usbWanted = false;
			result.statusText = "not tried: a safety file (usb-off.txt or elevation-off.txt) forbids it";
			return result;
		}
		s_searchUsb = result.usbWanted;

		const std::string helper = std::string(helperDir) + "/sandbox-elevator.elf";
		result.elevationTried = true;
		const elevation::Status status =
			elevation::request(elevation::Capability::filesystem, helper.c_str(), StepSink, &result.steps);
		result.attempts = elevation::attempts();
		result.elevated = status == elevation::Status::ok || status == elevation::Status::ok_unbalanced;
		result.unbalanced = status == elevation::Status::ok_unbalanced;
		char line[384];
		std::snprintf(line, sizeof(line), "%s (status %u, %d connect %s)", StatusWord(status),
					  static_cast<unsigned>(status), result.attempts, result.attempts == 1 ? "try" : "tries");
		result.statusText = line;

		// The SDK's Lapy daemon (ps5platform/elevation.h) reaches only /data, proven with a write there,
		// so it cannot serve /mnt: the helper ELF stays the path for USB drives. (OPEN-QUESTIONS.md.)

		if (result.elevated)
		{
			for (int n = 0; n < 8; ++n)
			{
				const std::string root = "/mnt/usb" + std::to_string(n);
				if (Exists(root))
					s_drives.push_back({root, "USB Drive " + std::to_string(n + 1), true});
			}
			// The console's other storage, as Crux2 and OGBox name it: ext0 is part of the internal storage,
			// ext1 the M.2 SSD in the expansion slot. Offered in the folder browser, never searched.
			if (Exists("/mnt/ext0"))
				s_drives.push_back({"/mnt/ext0", "Internal Storage", false});
			if (Exists("/mnt/ext1"))
				s_drives.push_back({"/mnt/ext1", "M.2 Storage", false});
			for (const Drive& drive : s_drives)
				result.drives.push_back(drive.root);
		}
		return result;
	}

	bool FindTitleFolderOutside(const EbootIdentity& running, char* out, size_t size, std::string& note)
	{
		static const char* const kFixed[] = {
			"/app0",
			"/data/homebrew/PPSA99250",
			"/mnt/sandbox/PPSA99250_000/app0",
			"/user/app/PPSA99250",
			"/mnt/ext0/homebrew/PPSA99250",
			"/mnt/ext1/homebrew/PPSA99250",
		};
		std::vector<std::string> candidates(std::begin(kFixed), std::end(kFixed));
		for (int n = 0; n < 8; ++n)
			candidates.push_back("/mnt/usb" + std::to_string(n) + "/homebrew/PPSA99250");
		const std::string* first = nullptr;
		for (const std::string& candidate : candidates)
		{
			if (!IsTitleFolder(candidate))
				continue;
			const EbootIdentity e = EbootOf(candidate.c_str());
			if (running.known && e.known && e.inode == running.inode && e.bytes == running.bytes && e.mtime == running.mtime)
			{
				std::snprintf(out, size, "%s", candidate.c_str());
				note = "the title folder is " + candidate + " (it holds the eboot.bin that runs)";
				return true;
			}
			if (!first)
				first = &candidate;
		}
		if (first)
		{
			std::snprintf(out, size, "%s", first->c_str());
			note = "the title folder is " + *first + " (the first found: none holds the eboot.bin that runs)";
			return true;
		}
		note = "the title folder was NOT found after leaving the sandbox (install the title in /data/homebrew/PPSA99250, "
			   "or put elevation-off.txt in /data/cemu)";
		return false;
	}

	const std::vector<Drive>& Drives()
	{
		return s_drives;
	}

	const std::vector<std::string>& UsbGameFolderNames()
	{
		static const std::vector<std::string> names = {"cemu", "cemu-ps5", "wiiu", "wii u", "games"};
		return names;
	}

	std::vector<std::string> UsbGameFolders(std::vector<std::string>* lines)
	{
		std::vector<std::string> folders;
		if (!s_searchUsb)
			return folders;
		for (const Drive& drive : s_drives)
		{
			if (!drive.removable)
				continue;
			unsigned found = 0, total = 0;
			if (DIR* dir = ::opendir(drive.root.c_str()))
			{
				while (const dirent* entry = ::readdir(dir))
				{
					if (entry->d_name[0] == '.')
						continue;
					const std::string path = drive.root + "/" + entry->d_name;
					struct stat st{};
					if (::stat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
						continue;
					++total;
					for (const std::string& name : UsbGameFolderNames())
						if (SameName(entry->d_name, name))
						{
							folders.push_back(path);
							++found;
							break;
						}
				}
				::closedir(dir);
			}
			if (lines)
				lines->push_back(drive.label + " " + drive.root + ": " + std::to_string(found) + (found == 1 ? " game folder" : " game folders") +
								 " (" + std::to_string(total) + " folders at its top)");
		}
		return folders;
	}
}
