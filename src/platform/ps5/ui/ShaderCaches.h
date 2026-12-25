// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Shader Caches, opened from the game's menu: what this console has cached for it, the
// download of the shader and pipeline caches other players made for it (chriztr's collection,
// https://chriztr.github.io/cemu_shader_and_pipeline_caches/), and Cemu's "Remove shader caches" (Cemu's
// game list has it in the game's menu too, wxGameList.cpp). The download asked for by the player asks
// again with its size; Play looks for it by itself first (Launcher.cpp). What was cached before stays (shadercache/CacheInstall.h). The page is drawn
// over the launcher; IShaderCaches does the work (frontend/ShaderCacheServices, a fake in the PC preview).
#pragma once

#include "ui/DrawKit.h"
#include "ui/Input.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstddef>
#include <cstdint>
#include <string>

namespace ps5::ui
{
	struct ShaderCacheInfo
	{
		size_t shaders = 0;
		size_t pipelines = 0;
		bool files = false; // there is something to remove
	};

	enum class CacheDownloadStage : uint8_t
	{
		Idle,
		Checking,	 // whether the collection has the game, and how large it is
		Question,	 // `bytes` says how large
		Downloading,
		Installing,
		Finished,	 // `message` says how it ended
		Failed,
	};

	struct CacheDownloadStatus
	{
		CacheDownloadStage stage = CacheDownloadStage::Idle;
		float progress = 0.f;
		uint64_t bytes = 0;
		bool newer = false; // Question: downloaded before, and the collection has a newer one
		std::string message;
	};

	class IShaderCaches
	{
	public:
		virtual ~IShaderCaches() = default;
		virtual ShaderCacheInfo Info(uint64_t titleId) = 0;
		virtual void StartDownload(uint64_t titleId) = 0;
		// Play was pressed: the game's caches are looked for, and taken when they are not this console's already.
		// False when there is nothing to wait for (they were looked for since Cemu was started). PollDownload follows it.
		virtual bool DownloadBeforeStart(uint64_t titleId) = 0;
		virtual void Answer(bool yes) = 0;
		virtual void CancelDownload() = 0;
		virtual CacheDownloadStatus PollDownload() = 0;
		// False and `error` when a file could not be removed.
		virtual bool Remove(uint64_t titleId, std::string& error) = 0;
	};

	class ShaderCachesUI
	{
	public:
		void Bind(IShaderCaches* caches) { m_caches = caches; }
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in);
		void Draw(Ctx& ctx, Theme& theme);

	private:
		enum class View : uint8_t { Overview, Download, RemoveQuestion, Removed };
		IShaderCaches* m_caches = nullptr;
		bool m_open = false;
		View m_view = View::Overview;
		int m_focus = 0; // 0 Download, 1 Remove
		uint64_t m_titleId = 0;
		std::string m_gameName;
		ShaderCacheInfo m_info;
		CacheDownloadStatus m_download;
		std::string m_removed;
		bool m_removeFailed = false;
	};
}
