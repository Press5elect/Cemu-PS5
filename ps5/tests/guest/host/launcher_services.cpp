// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's controllers and accounts (frontend/InputSetup.cpp, frontend/AccountServices.cpp)
// for cemu-guest-host's --input-test, with stand-ins for what is the console's: the boot log (standard
// output), the pad hub's raw buttons and the library that shows the accounts.
#undef Always // X11's macro, as in launcher_settings.cpp
#include "frontend/AccountServices.cpp"
#include "frontend/OnlineFiles.cpp"
#include "frontend/OnlineSignIn.cpp"
#include "frontend/BluetoothFirmware.cpp"
#include "frontend/GameSettingsFile.cpp"
#include "frontend/InputSetup.cpp"
#include "frontend/RealRemotes.cpp"
#include "frontend/RemotePads.cpp"

#include <cstdarg>

namespace ps5::bootlog
{
	bool Flush(double)
	{
		return true;
	}

	void Line(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		std::vprintf(format, args);
		va_end(args);
		std::putchar('\n');
	}
}

namespace ps5::ui
{
	uint32_t PadHubPS5::RawButtons(int) const { return 0; }
}
