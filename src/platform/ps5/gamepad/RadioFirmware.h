// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the program the Wi-Fi adapter's chip runs (gamepad/Rtl8821au.h), as its maker gives it to everyone in linux-firmware. It is
// not part of this port: Cemu fetches it once, when such an adapter is plugged in, checks it against the SHA-256 written down in
// Rtl8821au.h and keeps it in the folder "wifi" of the user data. The same way as a Bluetooth adapter's (frontend/BluetoothFirmware.h).
#pragma once

#include "gamepad/Rtl8821au.h"

namespace ps5::gamepad
{
	// Never waits: a file that is not there is fetched on a thread of its own, and tried again after half a minute when that failed.
	FirmwareAnswer RadioFirmware(std::vector<uint8_t>& bytes);
	void StopRadioFirmware();
}
