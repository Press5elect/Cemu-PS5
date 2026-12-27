// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes on the console: the settings file, the start and the end of the thread
// (input/WiiRemotes.h), and what the Controllers page shows. Which player has which is InputSetup.cpp's RemotesTick.
//
// wiiRemotes.xml in Cemu's settings folder has the keys of the paired Remotes (each good for one Bluetooth controller)
// and whether the console's own Bluetooth is used. It is written when one of these changes, and not otherwise.
#pragma once

#include "ui/Controllers.h"

namespace ps5::frontend
{
	// Whether the title left its sandbox: without that no USB device can be opened. Before StartRealRemotes.
	void SetRealRemotesSandbox(bool left);
	void StartRealRemotes(); // once; again it does nothing
	// Waits for the end of the links and of the thread, a second and a half at most.
	void StopRealRemotes();
	void RealRemotesView(ps5::ui::RealRemotes& remotes);
	void AllowConsoleRadio(bool allow); // and saves it
	// On the way to rest mode the links end and the USB node is closed; back from it they are looked for again.
	void RealRemotesPower();
}
