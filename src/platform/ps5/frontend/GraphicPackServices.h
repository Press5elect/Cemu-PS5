// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's graphic packs for the launcher and the In-Game Menu (ui/GraphicPacks.h's
// IGraphicPacks), with Cemu's GraphicPack2: a pack turned on or off and its presets changed as Cemu's
// graphic packs window does (src/gui/wxgui/GraphicPacksWindow2.cpp: at once while its game runs, unless
// it needs a restart), kept in settings.xml as Cemu keeps them, and the community packs' download as
// Cemu's DownloadGraphicPacksWindow does it, on a thread of its own (libcurl, the title's resolver,
// Mozilla's certificate list in resources/cacert.pem), extracted by gfxpack/PackInstall.
//
// Everything but the download's thread runs on the main thread (the launcher, and the game session's poll
// while the game is paused under the In-Game Menu). Boot-log lines start with "gfxpack:".
#pragma once

#include "ui/GraphicPacks.h"

#include <cstdint>
#include <string>

namespace ps5::frontend
{
	ps5::ui::IGraphicPacks& GraphicPacks();

	// Settings > Folders > Graphic Pack Folders into GraphicPack2's list (before GraphicPack2::LoadAll).
	void ApplyGraphicPackFolders();
	// Every pack loaded again (the folders changed, a download finished); never while a game runs.
	void ReloadGraphicPacks(const char* why);
	// The packs of the game that starts, for the boot log (after Cemu activated them), and the start of
	// its restart bookkeeping.
	void LogGraphicPacksAtStart(uint64_t titleId);
	// The download's thread stopped and joined (the title is closing).
	void StopGraphicPackDownload(bool titleEnds);
}
