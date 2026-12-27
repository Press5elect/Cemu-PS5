// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - whether the running game is saving, so it is neither paused nor ended in the middle of it.
//
// A game's save is many requests to the Wii U's file system (iosu_fsa.cpp): files made, written, closed, renamed.
// That side tells here of each one below the save folders. The frontend asks a Gate before it pauses the title
// (a paused game can be closed with the console's own menu) and before it ends it. The Wii U has no "the save is
// complete", so it is taken as complete when no request is being carried out and the game has let its saves be
// for a while: longer while a file it changed is still open. That while is the game's time: nothing passes while
// it is paused. A game that writes without an end is let go after kLongest, between two of its requests.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <string_view>
#include <vector>

namespace ps5::savewatch
{
	constexpr double kSettled = 1.0;  // seconds without a change, every changed file closed
	constexpr double kFileOpen = 3.0; // and with one still open
	constexpr double kLongest = 30.0;

	// ---- the file system's side, any thread. Paths are the Wii U's, whole.
	bool IsSave(std::string_view path);
	// A file opened to be written; `changed`: opening it made or emptied it.
	void Opened(const void* file, std::string_view path, bool changed);
	bool Watched(const void* file); // one of those
	void Wrote(const void* file);
	void Closed(const void* file);
	// A file or folder made, removed or renamed.
	void Changed(std::string_view path);
	// A request being carried out: the disk may take long over it.
	class Request
	{
	public:
		explicit Request(bool save);
		~Request();
		Request(const Request&) = delete;
		Request& operator=(const Request&) = delete;

	private:
		const bool m_save;
	};

	// ---- the frontend's side, one thread
	// The file on this console of a save's path; "" when it is none.
	std::string HostPath(std::string_view path, const std::string& mlc, uint64_t titleId);

	class Gate
	{
	public:
		// `line` gets the boot log's lines.
		Gate(std::string mlc, uint64_t titleId, std::function<void(const std::string&)> line);
		~Gate();
		// Regularly, with the seconds since the last time and whether the game ran in them.
		void Look(double seconds, bool running);
		// The game is saving, or what it saved is still on its way to the disk: not to be paused or ended.
		bool Saving() const { return m_saving && !(m_endless && Idle()); }

	private:
		static bool Idle();

		const std::string m_mlc;
		const uint64_t m_titleId;
		const std::function<void(const std::string&)> m_line;
		uint64_t m_seen;
		double m_quiet = 0.0, m_long = 0.0;
		bool m_saving = false, m_endless = false;
		std::future<std::string> m_toDisk;
	};
}
