// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the display's refresh rate: 60 Hz (59.94 Hz, the Wii U's TV rate; the default) or 120 Hz
// (119.88 Hz), variable refresh at 120 Hz, and how the guest's frames are paced on it.
//
// The approach and the driver's switches are Crux2's (ps5/frontend/ps5_host.cpp, the 120 Hz block, and
// ps5_pacing.h), as OGBox carries them (ps5/src/ogbox_display.cpp). The driver (PS5_Mesa
// src/vulkan/wsi/wsi_common_videoout.c) opens VideoOut once, at the first question about the display's
// modes, and decides the output's rate then:
//   - it tries the 119.88 Hz mode only for a title whose param.json declares it (attribute3 bit 0x40;
//     ours has 0x80040, as Crux2's and OGBox's). It reads /app0/sce_sys/param.json, or the file
//     PS5_VIDEOOUT_PARAM_JSON names; a title started outside its sandbox does not see /app0;
//   - PS5_VIDEOOUT_59HZ=1 declines the mode whatever param.json declares;
//   - PS5_VIDEOOUT_VRR=1 asks the output to leave its fixed rate once 119.88 Hz is taken (the driver then
//     sets the variable to "on" or "refused"). The call it makes for that is not exported by every
//     firmware, so the title answers the driver's weak hook (ps5_title_videoout_vrr_unpeg, Refresh.cpp)
//     with the function found while it runs (sys/SystemModules.h), as Crux2 and OGBox do;
//   - with the mode taken, the driver lists each size at 119.88 Hz first and at 59.94 Hz; without it, at
//     59.94 Hz only. Display.cpp takes 119.88 Hz when it was asked for and listed, 59.94 Hz otherwise.
// So AskRefreshRate runs before the renderer is made (frontend/LauncherDisplay.cpp), and the rate is
// fixed for the life of the process: a change of the setting applies at the next start.
//
// Pacing (a game's; the launcher itself runs at the display's rate). The
// guest's TV output is 59.94 Hz. At 119.88 Hz each guest frame must stay on screen for two refreshes,
// or a frame shown for one refresh next to one shown for three makes motion uneven:
// SetGuestPacing(guestHz) asks VideoOut to hold each flip (wsi_videoout_set_flip_rate: a flip shows
// for at least rate + 1 refreshes), as Crux2's PS5Pacing::Apply does for a 59.94 Hz game at
// 119.88 Hz. frontend/GameSession.cpp calls:
//   - SetGuestPacing(59.94) at the game's first picture (its renderer presenting, its swapchain made);
//   - SetGuestPacing(0) when the game has stopped, before the launcher is back (each refresh shows a
//     new frame);
//   - at 60 Hz the plan is one refresh a frame, the flip rate stays 0, and the calls change nothing.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace ps5::vulkan
{
	constexpr uint32_t kRefresh60Millihertz = 59940;
	constexpr uint32_t kRefresh120Millihertz = 119880;
	// param.json's attribute3 bit the driver reads for 120 Hz output (VIDEOOUT_ATTRIBUTE3_HIGH_FRAME_RATE).
	constexpr unsigned long kAttribute3HighFrameRate = 0x40;

	// Whether param.json's text declares 120 Hz output, read as the driver reads it: the first
	// "attribute3", the number after its colon (decimal, or hexadecimal with 0x), bit 0x40.
	inline bool DeclaresHighFrameRate(const char* text, unsigned long* attribute3 = nullptr)
	{
		if (attribute3)
			*attribute3 = 0;
		const char* at = text ? std::strstr(text, "\"attribute3\"") : nullptr;
		if (!at || !(at = std::strchr(at, ':')))
			return false;
		const unsigned long value = std::strtoul(at + 1, nullptr, 0);
		if (attribute3)
			*attribute3 = value;
		return (value & kAttribute3HighFrameRate) == kAttribute3HighFrameRate;
	}

	// How a guest's frames are paced on the display (Crux2's PS5Pacing::PlanFor, without its frame
	// generation and black frames).
	struct FlipPlan
	{
		unsigned refreshesPerFrame = 1; // the display's refreshes for each guest frame
		int flipRate = 0;				// VideoOut: each flip shown for at least flipRate + 1 refreshes
		bool fits = false;				// the rates agree within 5% at a whole number of refreshes (1 to 3)
	};

	// panelMillihertz: the display's rate (59940 or 119880); guestHz: the guest's frames a second
	// (0: no guest, every refresh may show a new frame).
	inline FlipPlan PlanFlipRate(uint32_t panelMillihertz, double guestHz)
	{
		FlipPlan plan;
		const double panel = panelMillihertz / 1000.0;
		if (!(panel > 1.0) || !(guestHz > 1.0))
			return plan;
		const double whole = std::round(panel / guestHz);
		const unsigned refreshes = whole < 1.0 ? 1u : static_cast<unsigned>(whole);
		const double ratio = panel / (guestHz * refreshes);
		if (refreshes > 3 || ratio < 0.95 || ratio > 1.05)
			return plan;
		plan.refreshesPerFrame = refreshes;
		plan.flipRate = static_cast<int>(refreshes) - 1;
		plan.fits = true;
		return plan;
	}

	// What was asked of the driver, and what it gave (the boot log, the self-test, capabilities.txt).
	struct RefreshReport
	{
		bool decided = false;		 // AskRefreshRate ran
		bool asked = false;			 // 120 Hz asked of the driver
		const char* why = "";		 // where the choice came from ("Graphics > Refresh Rate", ...)
		char declaration[192] = "";	 // the param.json the driver was pointed at ("" at 60 Hz)
		bool declared = false;		 // that file declares 120 Hz (attribute3 bit 0x40)
		unsigned long attribute3 = 0;
		bool vrrAsked = false;		 // PS5_VIDEOOUT_VRR=1 was set
		bool offered = false;		 // the driver lists 119.88 Hz modes (it took the mode)
		uint32_t surfaceMillihertz = 0; // the rate of the last display surface made (0 before)
		int flipRate = 0;			 // what SetGuestPacing last gave VideoOut
		bool Granted() const { return offered && surfaceMillihertz == kRefresh120Millihertz; }
		// The driver's answer to the VRR request: "on", "refused", "not tried" (no 119.88 Hz), "not asked".
		const char* Vrr() const;
	};

	// Before the renderer is made (VideoOut opens at the first question about the modes): sets the
	// driver's switches and logs them. want120: Graphics > Refresh Rate is 120 Hz (and not overruled);
	// vrr: Graphics > Variable Refresh Rate (VRR) is enabled (used at 120 Hz only); why: where the choice
	// came from, for the log.
	void AskRefreshRate(const char* titleFolder, bool want120, bool vrr, const char* why);

	const RefreshReport& Refresh();

	// Display.cpp, for each surface made: whether the driver listed 119.88 Hz modes, and the rate taken.
	void NoteSurfaceRate(bool offered120, uint32_t millihertz);

	// The rate in Hz for the boot log (59.94, 119.88), or 59.94 before a surface is made.
	double DisplayHz();

	// One boot-log line: asked, declared, granted, the rate, VRR (prefix: "display" or "selftest: ...").
	void LogRefresh(const char* prefix);

	// The guest's pacing on the display: VideoOut holds each flip for the plan's refreshes. guestHz 0:
	// no guest (one refresh a frame). Logged when the flip rate changes; returns VideoOut's answer (0
	// when taken, -1 without the driver's function).
	int SetGuestPacing(double guestHz);
}
