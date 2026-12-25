// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IGraphicPacks for the PC preview: invented packs in Cemu's folders (Graphics, Mods,
// Enhancements, Workarounds) with presets, and a download that goes through Cemu's stages one poll at a
// time, so the Graphic Packs page and the download's window can be pictured without Cemu, a network or
// the community's packs. This is a test tool, not part of the title.
#pragma once

#include "ui/GraphicPacks.h"

#include <algorithm>
#include <string>
#include <vector>

namespace ps5::preview
{
	class FakeGraphicPacks final : public ps5::ui::IGraphicPacks
	{
	public:
		FakeGraphicPacks()
		{
			using ps5::ui::PackInfo;
			PackInfo resolution;
			resolution.id = "graphics/resolution";
			resolution.name = "Resolution";
			resolution.folder = "Graphics";
			resolution.description = "Changes the resolution the game renders at.\n\nHigher resolutions need more of the GPU.";
			resolution.enabled = true;
			resolution.needsRestart = true;
			resolution.presets.push_back({"", {"1280x720 (Default)", "1920x1080", "2560x1440", "3840x2160"}, 1});
			m_packs.push_back(resolution);
			PackInfo shadows;
			shadows.id = "graphics/shadows";
			shadows.name = "Shadows";
			shadows.folder = "Graphics";
			shadows.description = "Changes the resolution of the shadows.";
			shadows.presets.push_back({"", {"50%", "100% (Default)", "200%", "300%"}, 1});
			m_packs.push_back(shadows);
			PackInfo fps;
			fps.id = "mods/fps";
			fps.name = "FPS++";
			fps.folder = "Mods";
			fps.description = "Lets the game run at a higher frame rate. The game's speed stays the same.";
			fps.enabled = true;
			fps.vsyncFrequency = 120;
			fps.presets.push_back({"FPS limit", {"30 FPS (Default)", "60 FPS"}, 1});
			fps.presets.push_back({"Frame average", {"Off", "8 frames (Default)", "32 frames"}, 1});
			m_packs.push_back(fps);
			PackInfo contrast;
			contrast.id = "enhancements/contrasty";
			contrast.name = "Contrasty";
			contrast.folder = "Enhancements";
			contrast.presets.push_back({"", {"Default", "Neutral", "Vibrant"}, 0});
			m_packs.push_back(contrast);
			PackInfo bloom;
			bloom.id = "workarounds/bloom";
			bloom.name = "Bloom fix";
			bloom.folder = "Workarounds";
			bloom.description = "Fixes the bloom on AMD GPUs.";
			bloom.defaultEnabled = true;
			bloom.enabled = true;
			m_packs.push_back(bloom);
		}

		std::vector<ps5::ui::PackInfo> PacksFor(uint64_t) override { return m_packs; }
		size_t Count() override { return 410; }
		bool SetEnabled(const std::string& id, bool on) override
		{
			for (auto& pack : m_packs)
				if (pack.id == id)
				{
					pack.enabled = on;
					if (running && pack.needsRestart)
					{
						m_restart = true;
						return false;
					}
				}
			return true;
		}
		bool SetPreset(const std::string& id, const std::string& category, const std::string& preset) override
		{
			for (auto& pack : m_packs)
				if (pack.id == id)
					for (auto& box : pack.presets)
						if (box.category == category)
							for (size_t i = 0; i < box.presets.size(); ++i)
								if (box.presets[i] == preset)
								{
									box.active = static_cast<int>(i);
									if (running && pack.needsRestart)
									{
										m_restart = true;
										return false;
									}
								}
			return true;
		}
		bool RestartPending() override { return m_restart; }
		void Save() override { ++saves; }
		std::string DownloadedRelease() override { return m_release; }
		bool GameRunning() override { return running; }

		// The download: Checking (2 polls), the question when packs were downloaded before, Downloading and
		// Extracting (a step each poll), then Finished.
		void StartDownload() override
		{
			m_status = {};
			m_status.stage = ps5::ui::PackDownloadStage::Checking;
			m_polls = 0;
		}
		void Answer(bool yes) override
		{
			if (m_status.stage != ps5::ui::PackDownloadStage::Question)
				return;
			if (!yes)
			{
				m_status.stage = ps5::ui::PackDownloadStage::Idle;
				return;
			}
			m_status.stage = ps5::ui::PackDownloadStage::Downloading;
			m_polls = 0;
		}
		// The start's check: notices given one a call (the preview puts them in).
		bool AutomaticUpdate(std::string& notice) override
		{
			++automaticCalls;
			if (automaticNotices.empty())
				return false;
			notice = automaticNotices.front();
			automaticNotices.erase(automaticNotices.begin());
			return true;
		}
		int automaticCalls = 0;
		std::vector<std::string> automaticNotices;
		void CancelDownload() override { m_status.stage = ps5::ui::PackDownloadStage::Idle; }
		ps5::ui::PackDownloadStatus PollDownload() override
		{
			using Stage = ps5::ui::PackDownloadStage;
			if (holdDownload)
				return m_status;
			++m_polls;
			switch (m_status.stage)
			{
			case Stage::Checking:
				if (m_polls >= 2)
				{
					m_status.release = "v1234";
					m_status.stage = m_release.empty() ? Stage::Downloading : Stage::Question;
					m_polls = 0;
				}
				break;
			case Stage::Downloading:
				m_status.progress = std::min(1.f, m_polls / 20.f);
				if (m_polls >= 20)
				{
					m_status.stage = Stage::Extracting;
					m_status.progress = 0.f;
					m_polls = 0;
				}
				break;
			case Stage::Extracting:
				m_status.progress = std::min(1.f, m_polls / 10.f);
				if (m_polls >= 10)
				{
					m_status.stage = Stage::Finished;
					m_status.message = "The community patches of v1234 are installed.";
					m_release = "v1234";
				}
				break;
			default: break;
			}
			return m_status;
		}

		bool running = false;	   // as while a game runs (the In-Game Menu's page)
		bool holdDownload = false; // the download stays where it is (for a picture)
		int saves = 0;

	private:
		std::vector<ps5::ui::PackInfo> m_packs;
		bool m_restart = false;
		std::string m_release = "v1233";
		ps5::ui::PackDownloadStatus m_status;
		int m_polls = 0;
	};
}
