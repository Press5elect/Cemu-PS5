// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Mods page, opened from the game's menu: the mods it has, which are on and in what
// order (the higher one wins a file two replace), one added from any folder, ZIP or .cemod file (the browser of
// Settings > Folders), one deleted. A .cemod mod is a program: turning it on first shows what it asks for. IMods does the work (frontend/ModServices.cpp, a fake in the PC preview).
#pragma once

#include "ui/DrawKit.h"
#include "ui/Input.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	class FoldersUI;

	struct ModRow
	{
		std::string name;
		bool enabled = false;
		bool package = false; // a .cemod file
	};

	// What a .cemod mod is and asks for, once its file was read (IMods::Notes).
	struct ModRequest
	{
		std::string error; // it cannot be used, and why
		std::string name, about; // its own name; "Version 1.0 by Somebody"
		std::string description;
		std::vector<std::string> asks;
		bool allowed = false; // the player's answer for exactly this file and these wishes
	};

	struct ModWork
	{
		enum class Stage : uint8_t { Idle, Adding, Deleting, Done, Failed } stage = Stage::Idle;
		float progress = 0.f; // Adding
		std::string message;  // Done, Failed
	};

	class IMods
	{
	public:
		virtual ~IMods() = default;
		// The first wins.
		virtual std::vector<ModRow> List(uint64_t titleId) = 0;
		// What is said about each of them, in the list's order, once it has been read: after a change, again.
		virtual bool Notes(uint64_t titleId, std::vector<std::string>& out) = 0;
		// Of one with ModRow::package, after Notes; false when it is not known.
		virtual bool Request(uint64_t titleId, const std::string& name, ModRequest& out) = 0;
		// The player allows what Request said. The mod is turned on with SetEnabled as any other.
		virtual bool Allow(uint64_t titleId, const std::string& name, std::string& error) = 0;
		// False with `error` when nothing was changed.
		virtual bool SetEnabled(uint64_t titleId, const std::string& name, bool on, std::string& error) = 0;
		virtual bool Move(uint64_t titleId, const std::string& name, int by, std::string& error) = 0;
		// On a thread of its own; PollWork follows it, and gives its end once.
		virtual void Add(uint64_t titleId, const std::string& source) = 0;
		virtual void Delete(uint64_t titleId, const std::string& name) = 0;
		virtual void CancelWork() = 0;
		virtual ModWork PollWork() = 0;
	};

	class ModsUI
	{
	public:
		void Bind(IMods* mods, FoldersUI* browser) { m_mods = mods; m_browser = browser; }
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme);
		void Hints(Ctx& ctx, Theme& theme) const;

	private:
		enum class View : uint8_t { List, DeleteQuestion, Allow, Working, Result };
		void Reload();
		void DrawAllow(Ctx& ctx, Theme& theme);
		IMods* m_mods = nullptr;
		FoldersUI* m_browser = nullptr;
		bool m_open = false;
		View m_view = View::List;
		uint64_t m_titleId = 0;
		std::string m_gameName;
		std::vector<ModRow> m_rows; // then "Add Mod..."
		std::vector<std::string> m_notes;
		bool m_notesRead = false;
		int m_focus = 0, m_scroll = 0;
		ModWork m_work;
		std::vector<ModRequest> m_requests; // of m_rows, after the notes; empty ones for mods that are no packages
		std::string m_error; // a change that was not made
		float m_time = 0.f;
	};
}
