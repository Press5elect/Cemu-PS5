// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one DualSense in Cemu's input system. See PS5PadController.h.

#include "input/api/PS5Pad/PS5PadController.h"

#include "platform/ps5/input/PadSource.h"

namespace ps5::bootlog
{
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
}

namespace in = ps5::input;

PS5PadController::PS5PadController(int slot)
	: base_type(make_uuid(slot), fmt::format("DualSense {}", slot + 1)), m_slot(slot)
{
	m_motion.handler.ps5_learn_at_rest();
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

void PS5PadController::UseAsPointer(bool stick, bool centre)
{
	std::scoped_lock lock(m_stateMutex);
	if (!m_pointer.on)
		m_touch.now = m_touch.before = {0.5f, 0.5f};
	m_pointer.on = true;
	m_pointer.stick = stick;
	m_pointer.centre = centre;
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
	// the console does not say that a batch of samples comes in the order of time
	std::stable_sort(samples, samples + count, [](const in::MotionSample& a, const in::MotionSample& b) { return a.timestampUs < b.timestampUs; });
	std::scoped_lock lock(m_stateMutex);
	glm::vec2 aim{};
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
		LogMotion(dt, s);
		// SDL's axes: a turn to the left is +Y, up is +X. 35 degrees are the TV's width.
		if (std::abs(s.motion.gyro[0]) + std::abs(s.motion.gyro[1]) > 0.02f)
			aim -= glm::vec2(s.motion.gyro[1], s.motion.gyro[0] * 16.f / 9.f) * (dt / 0.61f);
	}
	// the touch pad as the GamePad's touch screen
	m_touch.before = m_touch.now;
	m_touch.down = frame.touching;
	if (frame.touching)
		m_touch.now = {frame.touchX, frame.touchY};
	else if (m_pointer.on)
	{
		const auto now = std::chrono::steady_clock::now();
		const float dt = std::clamp(std::chrono::duration<float>(now - m_pointer.at).count(), 0.f, 0.05f);
		m_pointer.at = now;
		if (use_motion())
			m_touch.now += aim;
		if (m_pointer.stick && std::hypot(frame.rx, frame.ry) > 0.15f)
			m_touch.now += glm::vec2(frame.rx, frame.ry * 16.f / 9.f) * dt * 0.8f;
		if (m_pointer.centre && (frame.buttons & (1u << in::kR3)))
			m_touch.now = {0.5f, 0.5f};
		m_touch.now = glm::clamp(m_touch.now, glm::vec2(0.f), glm::vec2(1.f));
	}
	return result;
}

// The boot log's line about the motion, after 10 seconds of it and then once a minute: what the gyro gives, what is
// taken for its drift, and what the game gets.
void PS5PadController::LogMotion(float dt, const in::MotionSample& s)
{
	auto& l = m_motionLog;
	++l.samples;
	l.time += dt;
	for (int i = 0; i < 3; ++i)
	{
		l.sum[i] += s.motion.gyro[i];
		l.most[i] = std::max(l.most[i], std::fabs(s.motion.gyro[i]));
	}
	if (l.time < l.after)
		return;
	float turning[3], angle[3], acc[3];
	m_motion.latest.getGyrometer(turning);
	m_motion.latest.getVPADOrientation(angle);
	m_motion.latest.getVPADAccelerometer(acc);
	// the handler has the gyro as (x, -y, -z)
	ps5::bootlog::Line("input: player %d: motion: %.0f samples/s; gyro average %+.3f %+.3f %+.3f, most %.2f %.2f %.2f rad/s; taken for drift %+.3f %+.3f %+.3f; "
					   "the game: acceleration %+.2f %+.2f %+.2f, angle %+.3f %+.3f %+.3f",
					   m_slot + 1, l.samples / l.time, l.sum[0] / l.samples, l.sum[1] / l.samples, l.sum[2] / l.samples, l.most[0], l.most[1], l.most[2],
					   s.motion.gyro[0] - turning[0], s.motion.gyro[1] + turning[1], s.motion.gyro[2] + turning[2], acc[0], acc[1], acc[2],
					   angle[0], angle[1], angle[2]);
	l = {};
	l.after = 60.f;
}

MotionSample PS5PadController::get_motion_sample()
{
	std::scoped_lock lock(m_stateMutex);
	return m_motion.latest;
}

bool PS5PadController::has_position()
{
	std::scoped_lock lock(m_stateMutex);
	return m_touch.down || m_pointer.on;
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
	// Wiimote's pointer (the GamePad's touch screen does not ask); a Wii Remote's own pointer is always seen
	std::scoped_lock lock(m_stateMutex);
	return m_touch.down || m_pointer.on ? PositionVisibility::FULL : PositionVisibility::NONE;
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
