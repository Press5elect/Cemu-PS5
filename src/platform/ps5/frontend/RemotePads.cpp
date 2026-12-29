// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes on the frontend's pages (RemotePads.h).

#include "frontend/RemotePads.h"

#include "diag/bootlog.h"
#include "input/RemotePointer.h"
#include "input/WiiRemotes.h"
#include "input/api/Wiimote/NativeWiimoteController.h"

#include <array>
#include <chrono>
#include <memory>

namespace ps5::frontend
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		constexpr int kPlaces = ps5::input::WiiRemotes::kPlaces;

		struct Remote
		{
			uint32_t connection = 0;
			std::shared_ptr<NativeWiimoteController> pad;
			ps5::input::RemotePointer pointer;
			uint16_t buttons = 0;
			bool rumble = false;
			int said = -1; // in the boot log: what moves its cursor
		};
		std::array<Remote, kPlaces> s_remote;
		int s_owner = -1; // who has the cursor
		bool s_cursor = false;
		int s_rumbles = -1;
		Clock::time_point s_until{};

		uint32_t Buttons(uint16_t held)
		{
			static constexpr std::pair<int, uint32_t> map[] = {
				{kWiimoteButton_Left, ps5::ui::kLeft}, {kWiimoteButton_Right, ps5::ui::kRight}, {kWiimoteButton_Up, ps5::ui::kUp}, {kWiimoteButton_Down, ps5::ui::kDown},
				{kWiimoteButton_A, ps5::ui::kCross}, {kWiimoteButton_B, ps5::ui::kCircle}, {kWiimoteButton_One, ps5::ui::kSquare}, {kWiimoteButton_Two, ps5::ui::kTriangle},
				{kWiimoteButton_Plus, ps5::ui::kR2}, {kWiimoteButton_Minus, ps5::ui::kL2}, {kWiimoteButton_Home, ps5::ui::kHome}};
			uint32_t buttons = 0;
			for (const auto& [wii, button] : map)
				if (held >> wii & 1)
					buttons |= button;
			return buttons;
		}
	}

	void AddRemotes(ps5::ui::PadState& pad, float dt, bool cursor)
	{
		s_cursor = cursor;
		auto& remotes = ps5::input::WiiRemotes::Instance();
		for (int place = 0; place < kPlaces; ++place)
		{
			Remote& remote = s_remote[static_cast<size_t>(place)];
			const uint32_t connection = remotes.Connection(place);
			if (connection != remote.connection)
			{
				const bool rumble = remote.rumble;
				remote = {};
				remote.rumble = rumble;
				remote.connection = connection;
				if (connection)
					remote.pad = std::make_shared<NativeWiimoteController>(static_cast<size_t>(place));
				if (s_owner == place)
					s_owner = -1;
			}
			NativeWiimoteController::PS5Sample now;
			if (!remote.pad || !remote.pad->ps5_sample(now))
				continue;
			++pad.connected;
			const uint16_t pressed = now.buttons & ~remote.buttons;
			remote.buttons = now.buttons;
			if (pressed || s_owner < 0)
				s_owner = place;
			remote.pointer.Step({now.seen, now.position.x, now.position.y, now.gyro, now.speed[0], now.speed[1], now.roll, now.tilt, now.pitch}, dt);
			uint32_t buttons = Buttons(now.buttons);
			using By = ps5::input::RemotePointer::By;
			const By moved = remote.pointer.MovedBy();
			if (cursor && (moved == By::Gyro || moved == By::Tilt) && (buttons & ps5::ui::kTriangle))
			{
				buttons &= ~static_cast<uint32_t>(ps5::ui::kTriangle);
				if (pressed >> kWiimoteButton_Two & 1)
					remote.pointer.Centre();
			}
			pad.buttons |= buttons;
			if (const int by = static_cast<int>(remote.pointer.MovedBy()); cursor && by != remote.said && (by || remote.said > 0))
			{
				static constexpr const char* what[] = {"nothing (it lies still)", "the sensor bar", "the MotionPlus", "how it is held (no sensor bar in sight)"};
				remote.said = by;
				ps5::bootlog::Line("input: real Wii Remote %d: the cursor is moved by %s", place + 1, what[by]);
			}
			if (cursor && s_owner == place)
			{
				pad.pointer.shown = remote.pointer.Shown();
				pad.pointer.x = remote.pointer.X();
				pad.pointer.y = remote.pointer.Y();
				pad.pointer.roll = remote.pointer.Roll();
				pad.pointer.a = (now.buttons >> kWiimoteButton_A & 1) != 0;
			}
		}
	}

	bool PointerWantsGyro(int place)
	{
		const Remote& remote = s_remote[static_cast<size_t>(place)];
		return s_cursor && s_owner == place && remote.connection && remote.pointer.WantsGyro();
	}

	void SetRemoteRumble(int place, bool on) { s_remote[static_cast<size_t>(place)].rumble = on; }

	void RemoteTick()
	{
		if (s_owner < 0 || s_rumbles >= 0)
			return;
		Remote& remote = s_remote[static_cast<size_t>(s_owner)];
		if (!remote.rumble || !remote.pad)
			return;
		remote.pad->ps5_rumble(true);
		s_rumbles = s_owner;
		s_until = Clock::now() + std::chrono::milliseconds(45);
	}

	void RemotePadsTick()
	{
		if (s_rumbles < 0 || Clock::now() < s_until)
			return;
		if (Remote& remote = s_remote[static_cast<size_t>(s_rumbles)]; remote.pad)
			remote.pad->ps5_rumble(false);
		s_rumbles = -1;
	}
}
