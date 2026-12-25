// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IShaderCaches for the PC preview: a game with a few shaders cached and a collection
// that has more. The preview sets the download's stage itself.
#pragma once

#include "ui/ShaderCaches.h"

namespace ps5::preview
{
	class FakeShaderCaches final : public ps5::ui::IShaderCaches
	{
	public:
		ps5::ui::ShaderCacheInfo Info(uint64_t) override { return info; }
		void StartDownload(uint64_t) override
		{
			++downloads;
			status = {};
			status.stage = ps5::ui::CacheDownloadStage::Checking;
		}
		bool DownloadBeforeStart(uint64_t title) override
		{
			if (!beforeStart)
				return false;
			askedFor = title;
			status = {};
			status.stage = ps5::ui::CacheDownloadStage::Checking;
			return true;
		}
		void Answer(bool yes) override { answer = yes ? 1 : 0; }
		void CancelDownload() override { ++cancels; }
		ps5::ui::CacheDownloadStatus PollDownload() override { return status; }
		bool Remove(uint64_t, std::string&) override
		{
			info = {};
			return true;
		}

		ps5::ui::ShaderCacheInfo info{812, 1204, true};
		ps5::ui::CacheDownloadStatus status;
		bool beforeStart = false; // Play has something to look for
		uint64_t askedFor = 0;
		int downloads = 0, answer = -1, cancels = 0;
	};
}
