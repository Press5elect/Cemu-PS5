// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a save written to a temporary file, put in place only when it reached the disk whole.
//
// Cemu's XMLConfig (settings.xml and the other XML settings: src/config/XMLConfig.h's PS5 hunk) writes
// the new file next to the old one and renames it over. Upstream renames whatever was written, so a
// full disk or an I/O error left a cut settings.xml, which the next start read as no settings and
// saved over with the defaults. Here the stream's error state, fflush, fsync and fclose are all
// checked first; a save that failed removes its temporary file and leaves the old file as it was. A
// save that worked keeps the file it replaced as <target>.bak (renamed, not copied: no extra write),
// which XMLConfig reads when the file itself cannot be read.
#pragma once

#include <cstdio>

namespace ps5::storage
{
	// Ends a save written through file (opened on temporary): closes it whatever happens. written: the
	// writer's own verdict (tinyxml2's SaveFile). True when temporary replaced target.
	bool FinishSave(std::FILE* file, bool written, const char* temporary, const char* target);
}

// For src/config/XMLConfig.h (upstream Cemu: no PS5 header there).
bool CemuPS5_FinishSave(std::FILE* file, bool written, const char* temporary, const char* target);
