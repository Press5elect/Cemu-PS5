// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one DualSense in Cemu's input system. See PS5PadController.h.

#include "input/api/PS5Pad/PS5PadController.h"

#include "platform/ps5/input/PadSource.h"

namespace in = ps5::input;

PS5PadController::PS5PadController(int slot)
	: base_type(make_uuid(slot), fmt::format("DualSense {}", slot + 1)), m_slot(slot)
{
}

std::string PS5PadController::make_uuid(int slot)
{
	return fmt::format("{}", slot);
}

bool PS5PadController::is_connected()
{
	in::IPadSource* source = in::PadSource();
	in::PadFrame frame;
	return source && source->Frame(m_slot, frame) && frame.connected;
}

ControllerState PS5PadController::raw_state()
{
	ControllerState result{};
	in::IPadSource* source = in::PadSource();
	if (!source)
		return result;
	in::PadFrame frame;
	if (!source->Frame(m_slot, frame) || !frame.connected)
		return result;
	if (frame.menuHold)
	{
		// the In-Game Menu holds the pad (PadMath.h's MenuGate): nothing pressed, no motion, no touch; the
		// motion's next sample starts afresh, so the time the menu was open is not one long step
		std::scoped_lock lock(m_stateMutex);
		m_motion.takenAt = 0;
		m_touch.before = m_touch.now;
		m_touch.down = false;
		return result;
	}
	for (uint32 b = 0; b < in::kPadButtonCount; ++b)
		if (frame.buttons & (1u << b))
			result.buttons.SetButtonState(b, true);
	result.axis = {frame.lx, frame.ly};
	result.rotation = {frame.rx, frame.ry};
	result.trigger = {frame.lt, frame.rt};

	// the motion: every sample since the last state, through Cemu's motion handler as the SDL
	// controller's provider feeds it (SDLControllerProvider.cpp, SDL_EVENT_GAMEPAD_SENSOR_UPDATE)
	in::MotionSample samples[64];
	const int count = source->TakeMotion(m_slot, samples, 64);
	std::scoped_lock lock(m_stateMutex);
	for (int i = 0; i < count; ++i)
	{
		const in::MotionSample& s = samples[i];
		if (m_motion.takenAt == 0 || s.timestampUs <= m_motion.takenAt || s.timestampUs - m_motion.takenAt >= 10000000)
		{
			m_motion.takenAt = s.timestampUs; // the first sample, or one out of order: the next has a time step
			continue;
		}
		const float dt = std::min(1.f, static_cast<float>(static_cast<double>(s.timestampUs - m_motion.takenAt) / 1000000.0));
		m_motion.takenAt = s.timestampUs;
		const float ax = -s.motion.accel[0] / in::kSdlGravity;
		const float ay = -s.motion.accel[1] / in::kSdlGravity;
		const float az = -s.motion.accel[2] / in::kSdlGravity;
		const float gx = s.motion.gyro[0];
		const float gy = -s.motion.gyro[1];
		const float gz = -s.motion.gyro[2];
		m_motion.handler.processMotionSample(dt, gx, gy, gz, ax, -ay, -az);
		m_motion.latest = m_motion.handler.getMotionSample();
	}
	// the touch pad as the GamePad's touch screen
	m_touch.before = m_touch.now;
	m_touch.down = frame.touching;
	if (frame.touching)
		m_touch.now = {frame.touchX, frame.touchY};
	return result;
}

MotionSample PS5PadController::get_motion_sample()
{
	std::scoped_lock lock(m_stateMutex);
	return m_motion.latest;
}

bool PS5PadController::has_position()
{
	std::scoped_lock lock(m_stateMutex);
	return m_touch.down;
}

glm::vec2 PS5PadController::get_position()
{
	std::scoped_lock lock(m_stateMutex);
	return m_touch.now;
}

glm::vec2 PS5PadController::get_prev_position()
{
	std::scoped_lock lock(m_stateMutex);
	return m_touch.before;
}

PositionVisibility PS5PadController::GetPositionVisibility()
{
	// As Cemu's DSU controller's touch pad (DSUController::GetPositionVisibility): the finger is the
	// Wiimote's pointer, seen while the pad is touched (the GamePad's touch screen does not ask)
	std::scoped_lock lock(m_stateMutex);
	return m_touch.down ? PositionVisibility::FULL : PositionVisibility::NONE;
}

void PS5PadController::start_rumble()
{
	in::IPadSource* source = in::PadSource();
	float rumble;
	{
		std::scoped_lock lock(m_settings_mutex);
		rumble = m_settings.rumble;
	}
	if (!source || rumble <= 0)
		return;
	const uint8 level = static_cast<uint8>(std::clamp(rumble, 0.f, 1.f) * 255.f);
	source->SetRumble(m_slot, level, level); // as Cemu's SDL controller: both motors at the setting
}

void PS5PadController::stop_rumble()
{
	if (in::IPadSource* source = in::PadSource())
		source->SetRumble(m_slot, 0, 0);
}

std::string PS5PadController::get_button_name(uint64 button) const
{
	if (const char* name = in::PadButtonName(static_cast<uint32>(button)))
		return name;
	return base_type::get_button_name(button);
}
