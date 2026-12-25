// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Shader Caches page's work (ui/ShaderCaches.h's IShaderCaches): the collection asked
// for <title id>.zip, downloaded into memory on a thread of its own and merged into Cemu's
// shaderCache/transferable (shadercache/CacheInstall.h). The collection's version (its ETag) is kept beside
// the caches, <title id>_download.txt, so the same one is not downloaded twice. Everything but the
// download's thread runs on the main thread, in the launcher. Boot-log lines start with "shadercache:".
#pragma once

#include "ui/ShaderCaches.h"

namespace ps5::frontend
{
	ps5::ui::IShaderCaches& ShaderCaches();

	// The download stopped: before a game starts or the data folder moves, and when the title closes.
	void StopShaderCacheDownload(bool titleEnds);
}
