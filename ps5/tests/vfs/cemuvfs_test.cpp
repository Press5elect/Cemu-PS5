// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what Cemu's file access asks of the layer (CemuVfs.h): a virtual folder listed and a file
// opened by name without regard to case, a .wua on a share opened through the callback, and the
// move-aside replace (NeedsMoveAside and the plain-rename path). Run by ps5/tests/run-host-tests.sh.
#include "CemuVfs.h"
#include "ps5_vfs.h"
#include "ps5_vfs_internal.h"
#include <zarchive/zarchivereader.h>
#include <zarchive/zarchivewriter.h>

#include "../host_check.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace ps5vfs;

static void NewFileCb(const int32_t, void*) {}
static void WriteCb(const void* data, size_t length, void* ctx)
{
	auto* v = static_cast<std::vector<uint8_t>*>(ctx);
	v->insert(v->end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + length);
}

int main(int argc, char** argv)
{
	const std::string dir = argc > 1 ? argv[1] : "/tmp";

	// a .wua in memory, mounted as a share, opened through CemuVfs::OpenZArchive
	std::vector<uint8_t> wua;
	{
		ZArchiveWriter writer(NewFileCb, WriteCb, &wua);
		writer.MakeDir("00050000e0000000", true);
		writer.StartNewFile("00050000e0000000/meta.xml");
		const char* meta = "<menu/>";
		writer.AppendData(meta, 7);
		writer.Finalize();
	}
	Mount("/smb/share", CreateMemoryBackend({
		{"Game.wua", std::string((const char*)wua.data(), wua.size())},
		{"Extracted/code/app.rpx", "rpx"},
		{"Extracted/content/x", "x"},
		{"Extracted/meta/meta.xml", "m"},
	}));

	CHECK(ps5::vfs::IsVirtual(std::filesystem::path("/smb/share/Game.wua")), "a path on the share is virtual");
	CHECK(!ps5::vfs::IsVirtual(std::filesystem::path("/data/cemu")), "a real path is not virtual");

	// list a virtual folder
	{
		std::vector<ps5::vfs::Entry> entries;
		std::error_code ec;
		CHECK(ps5::vfs::List("/smb/share", entries, ec), "the share lists");
		CHECK(entries.size() == 2, "its root has two entries (got %zu)", entries.size());
	}

	// a folder in the order a game sees it: by name without regard to case, whatever the server's order
	{
		std::vector<ps5::vfs::Entry> entries;
		for (const char* name : {"Wor_1.bin", "Video_Common_1.bin", "gen_Common.bin", "video_Common_0.bin", "Gen_Common", "data.inf", "a_b", "aB"})
			entries.push_back({std::string("/x/") + name, name, false, 0});
		ps5::vfs::SortByName(entries);
		std::string order;
		for (const auto& e : entries)
			order += e.name + " ";
		CHECK(order == "aB a_b data.inf Gen_Common gen_Common.bin video_Common_0.bin Video_Common_1.bin Wor_1.bin ", "the names' order (got %s)", order.c_str());
	}

	// a file opened by a differing case (an NFS export is case-sensitive; findPathCI's equivalent)
	{
		auto r = ps5::vfs::OpenReader(std::filesystem::path("/smb/share/game.WUA"));
		CHECK(r != nullptr, "the file opens by a differing case");
	}

	// the .wua opened through the callback and read
	{
		ZArchiveReader* zar = ps5::vfs::OpenZArchive(std::filesystem::path("/smb/share/Game.wua"));
		CHECK(zar != nullptr, "the .wua on the share opens through the callback");
		if (zar)
		{
			ZArchiveNodeHandle node = zar->LookUp("00050000e0000000/meta.xml", true, false);
			CHECK(node != ZARCHIVE_INVALID_NODE && zar->GetFileSize(node) == 7, "a file inside it reads");
			delete zar;
		}
	}

	// extracted title parts, found through PS5-aware AnyExists / AnyIsDirectory wrappers
	CHECK(ps5::vfs::AnyIsDirectory(std::filesystem::path("/smb/share/Extracted/code")), "an extracted title's code folder is seen");

	// NeedsMoveAside: only USB-drive paths
	CHECK(ps5::vfs::NeedsMoveAside(std::filesystem::path("/mnt/usb0/game.bin")), "a USB path needs move-aside");
	CHECK(ps5::vfs::NeedsMoveAside(std::filesystem::path("/mnt/ext1/x")), "an ext drive needs move-aside");
	CHECK(!ps5::vfs::NeedsMoveAside(std::filesystem::path("/data/cemu/x")), "the console's storage does not");

	// the plain-rename path of ReplaceFile (not a USB path): from -> to
	{
		const std::string from = dir + "/cemu-ps5-from", to = dir + "/cemu-ps5-to";
		{ std::ofstream(from) << "new"; }
		{ std::ofstream(to) << "old"; }
		std::error_code ec;
		CHECK(ps5::vfs::ReplaceFile(from, to, ec) && !ec, "a plain replace succeeds");
		std::ifstream in(to);
		std::string got;
		in >> got;
		CHECK(got == "new", "the target holds the new bytes");
		std::remove(to.c_str());
	}

	std::printf("cemuvfs: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
