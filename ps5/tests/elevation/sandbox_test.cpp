// Cemu-PS5 - leaving the sandbox (sys/Sandbox.cpp) with Search USB Drives on, off and never set, and the safety files.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// With the setting off the title once stayed in its sandbox: the shares' file, which the title had written outside of
// it, could not be read there, and no game on a share started. argv[1] is a folder to work in.
#include "../host_check.h"
#include "../../../src/platform/ps5/sys/Sandbox.h"
#include "../../elevation/elevation.hpp"

#include <filesystem>
#include <fstream>

static int s_asked;

namespace elevation
{
	Status request(Capability, const char*, StepFn, void*) noexcept
	{
		++s_asked;
		return Status::ok;
	}
	int attempts() noexcept { return 1; }
}

int main(int, char** argv)
{
	namespace fs = std::filesystem;
	const fs::path data = fs::path(argv[1]) / "sandbox";
	fs::remove_all(data);
	fs::create_directories(data / "config");
	const auto leave = [&] {
		s_asked = 0;
		return ps5::sys::LeaveSandbox("/app0", (data / "config").c_str(), data.c_str());
	};
	const auto setting = [&](const char* value) {
		std::ofstream(data / "config/settings.xml") << "<content><Launcher><usb_drives>" << value << "</usb_drives></Launcher></content>";
	};

	auto result = leave();
	CHECK(s_asked == 1 && result.elevated && result.usbWanted, "no settings yet: asked %d", s_asked);
	setting("1");
	result = leave();
	CHECK(s_asked == 1 && result.elevated && result.usbWanted, "on: asked %d", s_asked);
	for (const char* off : {"0", "false"})
	{
		setting(off);
		result = leave();
		CHECK(s_asked == 1 && result.elevated, "off (%s): the sandbox is left all the same: asked %d", off, s_asked);
		CHECK(!result.usbWanted && ps5::sys::UsbGameFolders().empty(), "off (%s): no drive is searched", off);
	}
	setting("1");
	for (const char* file : {"usb-off.txt", "elevation-off.txt"})
	{
		std::ofstream(data / file) << "";
		result = leave();
		CHECK(s_asked == 0 && !result.elevated && !result.usbWanted, "%s forbids it: asked %d", file, s_asked);
		fs::remove(data / file);
	}
	std::printf("leaving the sandbox: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
