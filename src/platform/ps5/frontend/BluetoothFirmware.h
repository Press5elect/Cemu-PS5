// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the firmware a USB Bluetooth adapter needs at each power-up (input/bluetooth/Realtek.h), as its maker gives it to
// everyone in linux-firmware. It is not part of this port: Cemu fetches it once, when such an adapter is plugged in, checks it against
// the SHA-256 written down in Realtek.cpp and keeps it in the folder "bluetooth" of the user data.
#pragma once

#include "input/WiiRemotes.h"

namespace ps5::frontend
{
	// Never waits: a file that is not there is fetched on a thread of its own, and tried again after half a minute when that failed.
	ps5::input::WiiRemotes::FirmwareAnswer BluetoothFirmware(const ps5::bluetooth::realtek::Chip& chip, std::vector<uint8_t>& firmware, std::vector<uint8_t>& configuration);
	void StopBluetoothFirmware();
}
