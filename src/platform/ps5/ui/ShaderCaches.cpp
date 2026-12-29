// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Shader Caches page. See ShaderCaches.h.
#include "ui/ShaderCaches.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		// "12,345"
		std::string Number(size_t n)
		{
			std::string text = std::to_string(n);
			for (int i = static_cast<int>(text.size()) - 3; i > 0; i -= 3)
				text.insert(static_cast<size_t>(i), ",");
			return text;
		}

		std::string Megabytes(uint64_t bytes)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.1f MB", std::max(0.1, static_cast<double>(bytes) / 1e6));
			return text;
		}

		bool Busy(CacheDownloadStage stage)
		{
			return stage == CacheDownloadStage::Checking || stage == CacheDownloadStage::Downloading || stage == CacheDownloadStage::Installing;
		}
	}

	void ShaderCachesUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_caches)
			return;
		m_open = true;
		m_view = View::Overview;
		m_focus = 0;
		m_titleId = titleId;
		m_gameName = gameName;
		m_download = {};
		m_info = m_caches->Info(titleId);
	}

	void ShaderCachesUI::Input(const NavFrame& in)
	{
		if (!m_open)
			return;
		const auto overview = [this] {
			m_info = m_caches->Info(m_titleId);
			m_view = View::Overview;
			if (!m_info.files)
				m_focus = 0;
		};
		switch (m_view)
		{
		case View::Overview:
			if (in.Pressed(kCircle))
				m_open = false;
			else if ((in.Repeat(kUp) || in.Repeat(kDown)) && m_info.files)
				m_focus ^= 1;
			else if (in.Pressed(kCross) && m_focus == 0)
			{
				m_caches->StartDownload(m_titleId);
				m_download = m_caches->PollDownload();
				m_view = View::Download;
			}
			else if (in.Pressed(kCross))
				m_view = View::RemoveQuestion;
			break;
		case View::Download:
			m_download = m_caches->PollDownload();
			if (m_download.stage == CacheDownloadStage::Question)
			{
				if (in.Pressed(kCross))
					m_caches->Answer(true);
				else if (in.Pressed(kCircle))
				{
					m_caches->Answer(false);
					overview();
				}
			}
			else if (Busy(m_download.stage))
			{
				if (in.Pressed(kCircle))
					m_caches->CancelDownload();
			}
			else if (in.Pressed(kCross) || in.Pressed(kCircle))
				overview();
			break;
		case View::RemoveQuestion:
			if (in.Pressed(kCircle))
				m_view = View::Overview;
			else if (in.Pressed(kCross))
			{
				std::string error;
				m_removeFailed = !m_caches->Remove(m_titleId, error);
				// Cemu's words (wxGameList::RemoveCache)
				m_removed = m_removeFailed ? "Failed to remove the shader caches: " + error : "The shader caches were removed!";
				m_view = View::Removed;
			}
			break;
		case View::Removed:
			if (in.Pressed(kCross) || in.Pressed(kCircle))
				overview();
			break;
		}
	}

	void ShaderCachesUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody);
		const float smallSize = theme.S(theme.m.fontSmall);
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		constexpr float x0 = 460.f, x1 = 1460.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f;
		const float y0 = m_view == View::Overview ? 270.f : 360.f, y1 = m_view == View::Overview ? 810.f : 720.f;

		std::string title = "Shader Caches", text;
		bool bar = false;
		switch (m_view)
		{
		case View::Overview:
			text = m_info.shaders || m_info.pipelines
					   ? Number(m_info.shaders) + " shaders and " + Number(m_info.pipelines) + " pipelines are cached for this game."
					   : "Nothing is cached for this game yet. Cemu caches each shader the first time the game shows it.";
			break;
		case View::Download:
			switch (m_download.stage)
			{
			case CacheDownloadStage::Question:
				text = std::string(m_download.newer ? "Newer shader and pipeline caches" : "Shader and pipeline caches") + " are available for this game (" +
					   Megabytes(m_download.bytes) + "). Do you want to download and install them? What is cached already stays.";
				break;
			case CacheDownloadStage::Downloading:
				title = "Downloading shader caches...";
				text = Megabytes(m_download.bytes);
				bar = true;
				break;
			case CacheDownloadStage::Installing: title = "Installing..."; bar = true; break;
			case CacheDownloadStage::Finished: text = m_download.message; break;
			case CacheDownloadStage::Failed: title = "Error"; text = m_download.message; break;
			default: title = "Checking..."; break;
			}
			break;
		case View::RemoveQuestion:
			title = "Remove shader caches";
			text = "Remove the shader caches for " + m_gameName + "? The game then compiles each shader again when it shows it.";
			break;
		case View::Removed:
			title = m_removeFailed ? "Error" : "Shader caches removed";
			text = m_removed;
			break;
		}
		widget::Dialog(ctx, x0, y0, x1, y1, title.c_str());
		kit::TextEllipsis(dl, small, smallSize, theme.P(textX, y0 + 104.f), theme.S(textW), p.textSecondary, m_gameName.c_str());
		kit::TextWrapped(dl, regular, size, theme.P(textX, y0 + 146.f), theme.S(textW), p.text, text.c_str());
		if (bar)
		{
			const Rect track = ctx.R(textX, y0 + 220.f, textX + textW, y0 + 240.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			const float f = std::clamp(m_download.progress, 0.f, 1.f);
			if (f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
		}
		if (m_view == View::Overview)
		{
			ctx.Point(ctx.R(textX, y0 + 250.f, textX + textW, y0 + 314.f), &m_focus, 0);
			ctx.Point(ctx.R(textX, y0 + 322.f, textX + textW, y0 + 386.f), &m_focus, 1);
			widget::ActionRow(ctx, ctx.R(textX, y0 + 250.f, textX + textW, y0 + 314.f), Icon::Download, "Download shader caches", true, m_focus == 0 ? 1.f : 0.f);
			widget::ActionRow(ctx, ctx.R(textX, y0 + 322.f, textX + textW, y0 + 386.f), Icon::Refresh, "Remove shader caches", m_info.files, m_focus == 1 ? 1.f : 0.f);
			kit::TextWrapped(dl, small, smallSize, theme.P(textX, y0 + 404.f), theme.S(textW), p.textSecondary,
							 m_focus == 0 ? "Other players' caches from chriztr's collection. The next start of the game compiles them once and can take several minutes."
										  : "Deletes what is cached for this game, downloaded or its own.");
		}
		const bool asks = m_view == View::RemoveQuestion || (m_view == View::Download && m_download.stage == CacheDownloadStage::Question);
		const bool working = m_view == View::Download && Busy(m_download.stage);
		if (asks)
		{
			widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "Yes");
			widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "No");
		}
		else
			widget::CloseBar(ctx, 960.f, y1, m_view == View::Overview || working ? Glyph::Circle : Glyph::Cross,
							 m_view == View::Overview ? "Back" : working ? "Cancel" : "OK");
	}
}
