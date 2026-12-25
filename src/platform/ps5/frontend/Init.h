// SPDX-License-Identifier: MPL-2.0
// Derived from Cemu's start-up (src/main.cpp CemuCommonInit, src/gui/wxgui/CemuApp.cpp OnInit),
// Copyright (C) Cemu project contributors, MPL-2.0; it keeps that licence.
// PS5 changes Copyright (C) 2026 Press5elect (Cemu-PS5 by Press5elect; see ps5/notices/NOTICE).
//
// Cemu-PS5 - the headless init (frontend/Init.cpp).
#pragma once

namespace ps5::frontend
{
	// Cemu's start-up without a window: paths (the home folder /data/cemu and the data folder), settings.xml, mlc01, the core
	// (CafeSystem::Initialize), the title list (games/ and mlc01, scanned in the background) and the
	// save list. False if a step cannot go on (the boot log says which).
	bool HeadlessInit(const char* titleFolder);
	// settings.xml was not there before this start.
	bool FirstStart();
	// The MLC's folders and files where ActiveSettings says it is now (the data folder changed).
	bool PrepareMlc();
	void HeadlessShutdown();
}
