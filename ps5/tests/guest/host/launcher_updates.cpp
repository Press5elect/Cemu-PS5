// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Game Update on the PC, for ps5/tests/titles/run-update-test.py: the console's own service with the
// answer given here, then every file it installed against the same package read by Cemu (FSTVolume).
#undef Always
#include <unistd.h>
#include "frontend/UpdateServices.cpp"

#include "Cafe/Filesystem/FST/FST.h"
#include "Common/FileStream.h"

namespace
{
	// Every file of `from` in `installed`, the same; how many there are, or -1.
	int Compare(FSTVolume& volume, const std::string& folder, const fs::path& installed)
	{
		FSTDirectoryIterator it;
		if (!volume.OpenDirectoryIterator(folder, it))
			return -1;
		int files = 0;
		FSTFileHandle node;
		while (volume.Next(it, node))
		{
			const std::string name(volume.GetName(node));
			if (volume.HasLinkFlag(node))
				continue;
			if (volume.IsDirectory(node))
			{
				const int inside = Compare(volume, folder + name + "/", installed / name);
				if (inside < 0)
					return -1;
				files += inside;
				continue;
			}
			const auto expected = volume.ExtractFile(folder + name);
			std::unique_ptr<FileStream> file(FileStream::openFile2(installed / name));
			std::vector<uint8> found;
			if (!file)
				return -1;
			file->extract(found);
			if (found != expected || volume.HasCorruption())
			{
				std::printf("update test: %s%s is different\n", folder.c_str(), name.c_str());
				return -1;
			}
			++files;
		}
		return files;
	}
}

int UpdateTest(const std::string& what)
{
	using Stage = ps5::ui::UpdateStatus::Stage;
	// <title id>:<yes|no|cancel>[:<the package's folder>]
	const uint64 titleId = std::strtoull(what.c_str(), nullptr, 16);
	const std::string rest = what.substr(what.find(':') + 1), answer = rest.substr(0, rest.find(':'));
	const std::string package = rest.find(':') == std::string::npos ? "" : rest.substr(rest.find(':') + 1);
	CafeTitleList::JoinRefresh();
	auto& updates = ps5::frontend::GameUpdates();
	updates.Check(titleId);
	bool asked = false;
	for (;;)
	{
		const ps5::ui::UpdateStatus s = updates.Poll();
		if (s.stage == Stage::Question && !asked)
		{
			asked = true;
			std::printf("update test: offered v%u over %s%u, %llu bytes\n", s.version, s.installed ? "v" : "none", s.installedVersion, static_cast<unsigned long long>(s.total));
			updates.Answer(answer != "no");
		}
		if (s.stage == Stage::Downloading && answer == "cancel" && s.done > 100000)
			updates.Cancel();
		if (s.stage == Stage::Finished || s.stage == Stage::Failed)
		{
			std::printf("update test: %s: %s\n", s.stage == Stage::Failed ? "failed" : "finished", s.message.c_str());
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	ps5::frontend::StopGameUpdate(false);
	CafeTitleList::JoinRefresh();
	const uint64 updateId = (titleId & 0xFFFFFFFFull) | 0x0005000e00000000ull;
	uint16 version = 0;
	const bool has = CafeTitleList::HasTitle(updateId, version);
	std::printf("update test: Cemu has %s\n", has ? fmt::format("v{}", version).c_str() : "none");
	if (!package.empty())
	{
		std::unique_ptr<FSTVolume> volume(FSTVolume::OpenFromContentFolder(package));
		std::printf("update test: %d files as Cemu reads them\n", volume ? Compare(*volume, "", ActiveSettings::GetMlcPath("usr/title/{:08x}/{:08x}", static_cast<uint32>(updateId >> 32), static_cast<uint32>(updateId))) : -2);
	}
	std::fflush(stdout);
	_exit(0); // as the other modes: Cemu's static InputManager keeps its update thread
}
