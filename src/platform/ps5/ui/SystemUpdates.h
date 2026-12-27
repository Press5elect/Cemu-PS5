// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - System Updates (Home's dock): Cemu PS5 itself, from its releases on GitHub, the community patches
// and What's New. The updater is updates/TitleUpdate.h's; the community patches' download is GraphicPacks.h's.
#pragma once

#include "ui/Input.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx
#include "updates/ChangeLog.h"
#include "updates/TitleUpdate.h"

#include <string>
#include <vector>

namespace ps5::ui
{
	class IGraphicPacks;

	class ISystemUpdates
	{
	public:
		virtual ~ISystemUpdates() = default;
		virtual std::string Version() = 0; // the running one, "v0.0.1"
		virtual titleupdate::State State() = 0;
		virtual titleupdate::Status Status() = 0;
		virtual void Check() = 0;
		virtual void Download() = 0;
		virtual void Reinstall() = 0;
		virtual void Cancel() = 0;
		virtual bool Install() = 0; // true: the title has to close
		virtual std::vector<updates::NoteLine> NewerNotes() = 0; // what the newer releases bring
		virtual std::vector<updates::NoteLine> Changes() = 0;	 // the running version's and the older ones'
		// What came since the version that ran last; once, none on a first start.
		virtual std::vector<updates::NoteLine> ChangesSinceLastStart() = 0;
		// Each frame of the launcher while nothing else is open: the check at the start ("Automatically check for
		// updates"). True with a line to show when there is a newer version.
		virtual bool AutomaticCheck(std::string& notice) = 0;
	};

	class SystemUpdatesUI
	{
	public:
		void Bind(ISystemUpdates* updates, IGraphicPacks* packs, void (*quit)(void*), void* quitUser);
		void Open(bool newPatches);
		// What's New alone, after an update.
		void OpenChanges(std::vector<updates::NoteLine> lines);
		bool Active() const { return m_open; }
		// True: the community patches' download was asked for (the launcher opens it over this page).
		bool Input(const NavFrame& in);
		void Draw(Ctx& ctx, Theme& theme);
		void Hints(Ctx& ctx, Theme& theme) const;
		// Whether a newer Cemu PS5 waits: Home's button moves.
		bool Waiting() const;

	private:
		enum class View : uint8_t
		{
			List,
			Update, // the updater's window, whatever its state is
			Changes,
		};
		void StartUpdate();
		void DrawUpdate(Ctx& ctx, Theme& theme);
		void DrawNotes(Ctx& ctx, Theme& theme, float x0, float y0, float x1, float y1);
		void Scroll(const NavFrame& in);

		ISystemUpdates* m_updates = nullptr;
		IGraphicPacks* m_packs = nullptr;
		void (*m_quit)(void*) = nullptr;
		void* m_quitUser = nullptr;
		bool m_open = false, m_changesOnly = false, m_newPatches = false;
		View m_view = View::List;
		int m_focus = 0;
		titleupdate::Status m_status;
		int m_readyFrames = 0; // "Installing..." is on the screen before the files are renamed
		std::vector<updates::NoteLine> m_lines;
		bool m_linesOfUpdate = false;
		float m_scroll = 0.f, m_scrollEnd = 0.f;
	};
}
