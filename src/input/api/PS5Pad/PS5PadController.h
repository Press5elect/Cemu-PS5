// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one DualSense in Cemu's input system: the buttons (ps5::input::PadButton, by name), the
// sticks and triggers as Cemu's SDL controller gives them, the motion through Cemu's own motion
// handler with the SDL controller's steps, the touch pad as the GamePad's touch screen (a position,
// as a DSU client gives one), the motors at Cemu's rumble setting. The class has the shape of Cemu's
// own SDLController (input/api/SDL).
#pragma once

#include "input/api/Controller.h"
#include "input/api/PS5Pad/PS5PadControllerProvider.h"
#include "input/motion/MotionHandler.h"

#include <mutex>

namespace ps5::input
{
	struct MotionSample;
}

class PS5PadController : public Controller<PS5PadControllerProvider>
{
public:
	explicit PS5PadController(int slot);

	std::string_view api_name() const override
	{
		static_assert(to_string(InputAPI::PS5Pad) == "PS5Pad");
		return to_string(InputAPI::PS5Pad);
	}
	InputAPI::Type api() const override { return InputAPI::PS5Pad; }

	bool is_connected() override;

	bool has_motion() override { return true; }
	MotionSample get_motion_sample() override;

	bool has_position() override;
	glm::vec2 get_position() override;
	glm::vec2 get_prev_position() override;
	PositionVisibility GetPositionVisibility() override;

	bool has_rumble() override { return true; }
	void start_rumble() override;
	void stop_rumble() override;

	std::string get_button_name(uint64 button) const override;

	// A Wii Remote's pointer, which stays on the TV: the motion moves it (with Use motion), a finger on the touch
	// pad puts it where it is, and the right stick moves it and R3 centres it where they are free.
	void UseAsPointer(bool stick, bool centre);

	int slot() const { return m_slot; }
	static std::string make_uuid(int slot);

protected:
	ControllerState raw_state() override;

private:
	void LogMotion(float dt, const ps5::input::MotionSample& s);

	int m_slot;
	std::mutex m_stateMutex; // what is kept between two states
	struct
	{
		WiiUMotionHandler handler;
		MotionSample latest{};
		uint64 takenAt = 0; // the last sample's time, in microseconds; 0: the next one begins anew
	} m_motion;
	struct
	{
		int samples = 0;
		float time = 0.f, after = 10.f;
		double sum[3]{};
		float most[3]{};
	} m_motionLog;
	struct
	{
		bool down = false;
		glm::vec2 now{}, before{};
	} m_touch;
	struct
	{
		bool on = false, stick = false, centre = false;
		std::chrono::steady_clock::time_point at{};
	} m_pointer; // its place is m_touch's
};
