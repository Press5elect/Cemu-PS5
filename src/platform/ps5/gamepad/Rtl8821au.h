// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - USB Wi-Fi adapters with Realtek's RTL8811AU or RTL8821AU chip (TP-Link's Archer T2U Nano and others) as the
// GamePad's access point. gamepad/Radio.h is what the rest of the port sees of it.
#pragma once

#include "gamepad/Radio.h"
#include "usb/UsbBus.h"

namespace ps5::gamepad
{
	// The chip runs a program of its maker's, given to it at each start. It is not part of this port (RadioFirmware.h fetches it).
	struct FirmwareFile
	{
		const char* name;
		const char* commit; // of linux-firmware, the one that has this file
		uint32_t size;
		const char* sha256;
	};
	inline constexpr FirmwareFile kRtl8821aFirmware{"rtw8821a_fw.bin", "51e6cf447da26f8be0856f65c364929755ba62fa", 31898,
		"4693ece655044d96f81bd3f3e8db14dc352b493219c4fd0a75788a6fbd9eac3c"};

	enum class FirmwareAnswer : uint8_t { Here, Coming, Missing };
	// Who has the firmware; to be set before OpenRadio (RadioFirmware, on the console). Must not wait.
	void SetFirmware(std::function<FirmwareAnswer(std::vector<uint8_t>& bytes)> provider);

	// OpenRadio on a bus of the caller's (the tests).
	std::unique_ptr<Radio> OpenRtl8821au(ps5::usb::Bus& bus, std::string& name, std::string& why);
}
