// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's update from Nintendo's servers, opened from the game's menu: looked for, offered with its
// version and size, downloaded and installed. Drawn over the launcher; IGameUpdates does the work
// (frontend/UpdateServices, a fake in the PC preview).
#pragma once

#include "ui/DrawKit.h"
#include "ui/Input.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstdint>
#include <string>

namespace ps5::ui
{
	struct UpdateStatus
	{
		enum class Stage : uint8_t
		{
			Checking,
			Question,	 // `version` and `total` say what it is
			Downloading, // `done` of `total`
			Installing,
			Finished, // `message` says how it ended
			Failed,
		} stage = Stage::Checking;
		uint16_t version = 0;
		bool installed = false; // an older one, `installedVersion`
		uint16_t installedVersion = 0;
		uint64_t done = 0, total = 0; // bytes
		std::string message;
	};

	class IGameUpdates
	{
	public:
		virtual ~IGameUpdates() = default;
		virtual void Check(uint64_t titleId) = 0; // on a thread of its own; Poll follows it
		virtual void Answer(bool yes) = 0;
		virtual void Cancel() = 0;
		virtual UpdateStatus Poll() = 0;
	};

	class UpdateUI
	{
	public:
		void Bind(IGameUpdates* updates) { m_updates = updates; }
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme);

	private:
		IGameUpdates* m_updates = nullptr;
		bool m_open = false;
		std::string m_gameName;
		UpdateStatus m_status;
		// how fast, over the last seconds
		float m_time = 0.f, m_rate = 0.f;
		uint64_t m_from = 0;
	};
}
