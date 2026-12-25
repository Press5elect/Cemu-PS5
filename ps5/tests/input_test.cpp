// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the DualSense maths on the PC (src/platform/ps5/input/PadMath): the sticks and triggers
// as Cemu's SDL controller gives them, the buttons of a sample, the touch filter (a click is a button,
// not a touch; a tap is still a touch), the GamePad touch point within 2% of the finger's place, the
// motion units as SDL's, the players' light bar colours, and the In-Game Menu's hold on a pad (MenuGate:
// nothing reaches the game while the menu is open, nor after it closes until every button is let go).
//
//   clang++ -std=c++20 -I src/platform/ps5 -I ps5/tests ps5/tests/input_test.cpp src/platform/ps5/input/PadMath.cpp
#include "input/PadMath.h"
#include "ui/Input.h"

#include "host_check.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace ps5::input;

static void Sticks()
{
	CHECK(StickAxis(0) == -1.f, "stick fully left: %f", StickAxis(0));
	CHECK(StickAxis(255) == 1.f, "stick fully right: %f", StickAxis(255));
	CHECK(std::fabs(StickAxis(128)) < 0.005f, "stick centred: %f", StickAxis(128));
	// SDL: 128 * 257 - 32768 = 128 -> 128 / 32767
	CHECK(std::fabs(StickAxis(128) - 128.f / 32767.f) < 1e-6f, "the centre as SDL gives it");
	CHECK(Trigger(0) == 0.f && Trigger(255) == 1.f, "trigger ends: %f %f", Trigger(0), Trigger(255));
	CHECK(std::fabs(Trigger(128) - 0.502f) < 0.01f, "trigger half-way: %f", Trigger(128));
	float last = -2.f;
	bool monotonic = true;
	for (int v = 0; v < 256; ++v)
	{
		monotonic &= StickAxis(static_cast<uint8_t>(v)) >= last;
		last = StickAxis(static_cast<uint8_t>(v));
	}
	CHECK(monotonic, "the stick axis only grows");
}

static void Buttons()
{
	RawPad raw;
	raw.connected = true;
	raw.buttons = kPadCross | kPadL1 | kPadUp | kPadOptions;
	raw.l2 = 200;
	PadFrame f = MakeFrame(raw, 1920);
	CHECK(f.connected, "connected");
	CHECK(f.buttons == ((1u << kCross) | (1u << kL1) | (1u << kUp) | (1u << kL2)), "Cross, L1, Up, L2 and never Options: %x", f.buttons);
	CHECK(std::fabs(f.lt - Trigger(200)) < 1e-6f, "the trigger's value");
	raw.l2 = 0;
	raw.buttons = kPadTouchPad;
	raw.touchCount = 1;
	raw.touch[0].x = 300;
	f = MakeFrame(raw, 1920);
	CHECK(f.buttons == ((1u << kTouchPadClick) | (1u << kTouchPadLeftClick)), "a click on the left half: %x", f.buttons);
	raw.touch[0].x = 1500;
	f = MakeFrame(raw, 1920);
	CHECK(f.buttons == ((1u << kTouchPadClick) | (1u << kTouchPadRightClick)), "a click on the right half: %x", f.buttons);
	raw.buttons = kPadCross | kPadIntercepted;
	f = MakeFrame(raw, 1920);
	CHECK(f.buttons == 0 && f.connected, "a sample the shell has is no input but still connected");
	for (uint32_t b = 0; b < kPadButtonCount; ++b)
		CHECK(PadButtonName(b) != nullptr, "button %u has a name", b);
	CHECK(PadButtonName(kPadButtonCount) == nullptr, "no name past the last");
}

static void Touch()
{
	TouchFilter filter;
	TouchConfig config;
	filter.Configure(config);
	bool touching = false;
	float x = 0, y = 0;
	uint64_t t = 1000000;
	// a finger held: given after the hold-off
	filter.Update(t, true, 960, 540, false, touching, x, y);
	CHECK(!touching, "held back at first");
	filter.Update(t + 50000, true, 960, 540, false, touching, x, y);
	CHECK(!touching, "still held back at 50 ms");
	filter.Update(t + 100000, true, 960, 540, false, touching, x, y);
	CHECK(touching, "given after 100 ms");
	filter.Update(t + 110000, false, 0, 0, false, touching, x, y);
	CHECK(!touching, "lifted");
	// a click: never a touch until the finger lifts
	t += 1000000;
	filter.Update(t, true, 1500, 500, false, touching, x, y);
	filter.Update(t + 30000, true, 1500, 500, true, touching, x, y);
	CHECK(!touching, "a click takes the touch");
	filter.Update(t + 200000, true, 1500, 500, false, touching, x, y);
	CHECK(!touching, "still not a touch after the click while the finger is down");
	filter.Update(t + 210000, false, 0, 0, false, touching, x, y);
	// a tap: given for 50 ms after the lift
	t += 1000000;
	filter.Update(t, true, 100, 100, false, touching, x, y);
	filter.Update(t + 40000, false, 0, 0, false, touching, x, y);
	CHECK(touching, "a tap is given");
	filter.Update(t + 95000, false, 0, 0, false, touching, x, y);
	CHECK(!touching, "the tap ends after 50 ms");

	// The GamePad's touch point within 2% of the finger's place on the pad, across the pad
	double worst = 0;
	for (int py = 0; py < 1080; py += 7)
		for (int px = 0; px < 1920; px += 11)
		{
			TouchFilter f;
			f.Configure(config);
			f.Update(0, true, static_cast<uint16_t>(px), static_cast<uint16_t>(py), false, touching, x, y);
			f.Update(200000, true, static_cast<uint16_t>(px), static_cast<uint16_t>(py), false, touching, x, y);
			int tpX = 0, tpY = 0;
			VpadTouchPoint(x, y, tpX, tpY);
			// back to the GamePad screen's 0..1 as VPADController maps it
			const double sx = (tpX - 92.0) / 3883.0, sy = (4095.0 - 254.0 - tpY) / 3694.0;
			worst = std::max({worst, std::fabs(sx - px / 1919.0), std::fabs(sy - py / 1079.0)});
		}
	std::printf("  touch: the worst difference between the finger and the GamePad touch point: %.4f%%\n", worst * 100.0);
	CHECK(worst < 0.02, "the touch point within 2%%: %.4f", worst);
	int tpX = 0, tpY = 0;
	VpadTouchPoint(0.f, 0.f, tpX, tpY);
	CHECK(tpX == 92 && tpY == 3841, "the top left as the GamePad's: %d %d", tpX, tpY);
}

static void Motion()
{
	RawPad raw;
	raw.accel[1] = 1.f; // 1 g
	raw.gyro[0] = 0.5f;
	const SdlMotion m = ToSdlMotion(raw);
	CHECK(std::fabs(m.accel[1] - 9.81f) < 1e-4f, "1 g is 9.81 m/s^2 as SDL gives it: %f", m.accel[1]);
	CHECK(m.gyro[0] == 0.5f, "rad/s as SDL gives it");
	// Cemu's SDL controller then divides by 9.81 (and flips the sign): back to 1 g
	CHECK(std::fabs(-m.accel[1] / kSdlGravity + 1.f) < 1e-6f, "Cemu's SDL steps give -1 g back");
}

static void Lights()
{
	uint8_t rgb[3];
	PlayerColour(1, rgb);
	CHECK(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 255, "player 1 blue");
	PlayerColour(2, rgb);
	CHECK(rgb[0] == 255 && rgb[1] == 0 && rgb[2] == 0, "player 2 red");
	PlayerColour(3, rgb);
	CHECK(rgb[1] == 255, "player 3 green");
	PlayerColour(4, rgb);
	CHECK(rgb[0] == 255 && rgb[2] == 255, "player 4 pink");
}

// What the game gets of one sample through the hold, as PadHubPS5::Frame gives it.
static PadFrame GameFrame(MenuGate& gate, const RawPad& raw)
{
	const PadFrame frame = MakeFrame(raw, 1920);
	if (gate.Sample(raw.buttons != 0 || frame.buttons != 0))
		std::printf("  (the hold cleared: the game has the pad again)\n");
	if (!gate.GameSees())
	{
		PadFrame held;
		held.connected = frame.connected;
		held.menuHold = true;
		return held;
	}
	return frame;
}

static bool AtRest(const PadFrame& f)
{
	return f.buttons == 0 && f.lx == 0.f && f.ly == 0.f && f.rx == 0.f && f.ry == 0.f && f.lt == 0.f && f.rt == 0.f && !f.touching;
}

static void MenuHold()
{
	MenuGate gate;
	RawPad raw;
	raw.connected = true;
	// L1 + R1 held to open the menu: the game sees them until the menu opens (the hold to open is the game's)
	raw.buttons = kPadL1 | kPadR1;
	PadFrame f = GameFrame(gate, raw);
	CHECK((f.buttons & (1u << kL1)) && (f.buttons & (1u << kR1)), "before the menu the game has the pad");
	gate.MenuOpened();
	f = GameFrame(gate, raw);
	CHECK(AtRest(f) && f.menuHold && f.connected, "the menu opened with L1 + R1 still held: the game sees nothing pressed");
	// navigating the menu: Cross, the d-pad, a stick pushed, a trigger, the touch pad
	raw.buttons = kPadCross | kPadDown;
	raw.lx = 255;
	raw.r2 = 255;
	f = GameFrame(gate, raw);
	CHECK(AtRest(f), "the menu's navigation never reaches the game (buttons %#x, lx %f, rt %f)", f.buttons, f.lx, f.rt);
	raw.buttons = 0;
	raw.lx = 128;
	raw.r2 = 0;
	f = GameFrame(gate, raw);
	CHECK(AtRest(f) && !gate.GameSees(), "nothing held, the menu still open: still the menu's");
	// Circle closes the menu and is still down
	raw.buttons = kPadCircle;
	f = GameFrame(gate, raw);
	gate.MenuClosed(true);
	CHECK(gate.WaitingForRelease(), "closed with Circle down: the hold waits for the release");
	for (int n = 0; n < 5; ++n)
	{
		f = GameFrame(gate, raw);
		CHECK(AtRest(f) && f.menuHold, "Circle still held after the close: the game sees nothing (sample %d)", n);
	}
	// another button joins while Circle is held, then Circle goes: still held until both are up
	raw.buttons = kPadCircle | kPadSquare;
	CHECK(AtRest(GameFrame(gate, raw)), "a second button down while the closing press is held: nothing");
	raw.buttons = kPadSquare;
	CHECK(AtRest(GameFrame(gate, raw)), "Circle let go, Square still down: nothing (every button must be let go)");
	// a trigger half-way down counts as a button
	raw.buttons = 0;
	raw.l2 = 200;
	CHECK(AtRest(GameFrame(gate, raw)), "the L2 trigger half-way down still holds the pad");
	raw.l2 = 0;
	raw.lx = 0; // a stick pushed is not a button: the release frees the pad with the stick as it is
	f = GameFrame(gate, raw);
	CHECK(gate.GameSees() && !f.menuHold && f.lx == -1.f, "every button let go: the game has the pad again, the stick as it is");
	raw.buttons = kPadCircle;
	f = GameFrame(gate, raw);
	CHECK(f.buttons == (1u << kCircle), "a new press of Circle after the release is the game's");
	CHECK(!gate.Sample(false), "the hold clears once per close");

	// closed with nothing down (Resume chosen and Cross let go in between): free at the next sample
	MenuGate g2;
	g2.MenuOpened();
	g2.MenuClosed(true);
	RawPad idle;
	idle.connected = true;
	CHECK(g2.Sample(false) && g2.GameSees(), "closed with nothing down: the next sample frees the pad");
	// a pad that is not there when the menu closes is free at once (it has nothing held)
	MenuGate g3;
	g3.MenuOpened();
	g3.MenuClosed(false);
	CHECK(g3.GameSees() && !g3.WaitingForRelease(), "a pad not connected at the close is free at once");
	// closing twice, or closing a menu that never opened, changes nothing
	MenuGate g4;
	g4.MenuClosed(true);
	CHECK(g4.GameSees(), "a close without an open holds nothing");
}

// A button held from the screen before (the Cross that chose Return to Library) presses nothing on the next one.
static void NavBegin()
{
	namespace ui = ps5::ui;
	ui::PadState held, idle;
	held.connected = idle.connected = 1;
	held.buttons = ui::kCross;
	ui::NavInput fresh;
	CHECK((fresh.Update(held, 0.f).pressed & ui::kCross) != 0, "without Begin a held button is a press (the case Begin is for)");
	ui::NavInput nav;
	nav.Begin(held);
	uint32_t pressed = 0;
	for (int i = 0; i < 120; ++i)
	{
		const ui::NavFrame f = nav.Update(held, 1.f / 60.f);
		pressed |= f.pressed | f.repeated;
	}
	CHECK(pressed == 0, "held for two seconds after Begin: no press, no repeat");
	CHECK(nav.Update(idle, 1.f / 60.f).pressed == 0, "let go: no press");
	CHECK((nav.Update(held, 1.f / 60.f).pressed & ui::kCross) != 0, "pressed again: a press");
	ui::PadState down = idle;
	down.buttons = ui::kDown;
	ui::NavInput list;
	list.Begin(down);
	pressed = 0;
	for (int i = 0; i < 120; ++i)
		pressed |= list.Update(down, 1.f / 60.f).repeated;
	CHECK(pressed == 0, "a direction held from before does not scroll");
	ui::NavInput none;
	none.Begin(idle);
	CHECK((none.Update(held, 1.f / 60.f).pressed & ui::kCross) != 0, "nothing held at Begin: the first press counts");
}

int main()
{
	Sticks();
	Buttons();
	Touch();
	Motion();
	Lights();
	MenuHold();
	NavBegin();
	std::printf("input test: %u checks, %u failed: %s\n", g_checks, g_failed, g_failed ? "FAIL" : "pass");
	return g_failed ? 1 : 0;
}
