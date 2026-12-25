// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the display's refresh rate. See Refresh.h.
//
// Console functions used, and where each is declared:
//   setenv, getenv, fopen, fread                 the SDK's libc
//   wsi_videoout_set_flip_rate                   PS5_Mesa src/vulkan/wsi/wsi_common_videoout.c (PUBLIC, in
//                                                the RADV archive linked into the title; weak here, as
//                                                wsi_videoout_take_wait_stats is in LauncherDisplay.cpp)
//   sceVideoOutVrrUnpegFromFixedRate             found while the title runs (sys/SystemModules.h), by its
//                                                NID T4ucGB8CsnM, as Crux2 (ps5/frontend/ps5_host.cpp) and
//                                                OGBox (ps5/src/platform/ps5_modules.cpp) find it

#include "vulkan/Refresh.h"

#include "diag/bootlog.h"
#include "sys/SystemModules.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>

extern "C" int wsi_videoout_set_flip_rate(int rate) __attribute__((weak));

namespace
{
	ps5::vulkan::RefreshReport s_report;
	std::mutex s_pacingLock;

	constexpr const char* kNoHighFrameRate = "PS5_VIDEOOUT_59HZ";
	constexpr const char* kParamJson = "PS5_VIDEOOUT_PARAM_JSON";
	constexpr const char* kVrr = "PS5_VIDEOOUT_VRR";

	// The file as the driver reads it (its first 16 KiB).
	bool ReadDeclaration(const char* path, unsigned long& attribute3, bool& there)
	{
		attribute3 = 0;
		FILE* file = std::fopen(path, "rb");
		there = file != nullptr;
		if (!file)
			return false;
		static char text[16384];
		const size_t length = std::fread(text, 1, sizeof(text) - 1, file);
		std::fclose(file);
		text[length] = '\0';
		return ps5::vulkan::DeclaresHighFrameRate(text, &attribute3);
	}
}

// The driver's hook for variable refresh (PS5_Mesa's wsi_common_videoout.c: a weak reference, null
// unless the title defines it). -1 when the console has no such function: the driver then refuses VRR and
// keeps 119.88 Hz as configured. Crux2's (ps5/frontend/ps5_host.cpp) and OGBox's.
extern "C" int ps5_title_videoout_vrr_unpeg(int32_t handle)
{
	using UnpegFn = int (*)(int32_t);
	static const UnpegFn unpeg = [] {
		const UnpegFn found = reinterpret_cast<UnpegFn>(
			ps5::sys::FindFunction("libSceVideoOut", "sceVideoOutVrrUnpegFromFixedRate", "T4ucGB8CsnM"));
		ps5::bootlog::Line("display: sceVideoOutVrrUnpegFromFixedRate %s", found ? "found" : "not on this console: no variable refresh");
		return found;
	}();
	return unpeg ? unpeg(handle) : -1;
}

namespace ps5::vulkan
{
	const char* RefreshReport::Vrr() const
	{
		if (!vrrAsked)
			return "not asked";
		// The driver tries VRR only once it has put the output at 119.88 Hz; without that, whatever the
		// variable holds is not an answer.
		if (!offered)
			return "not tried";
		const char* answer = std::getenv(kVrr);
		if (answer && std::strcmp(answer, "on") == 0)
			return "on";
		if (answer && std::strcmp(answer, "refused") == 0)
			return "refused";
		return "not tried";
	}

	void AskRefreshRate(const char* titleFolder, bool want120, bool vrr, const char* why)
	{
		RefreshReport& r = s_report;
		r.decided = true;
		r.why = why;
		r.vrrAsked = false;
		if (!want120)
		{
			// 59.94 Hz whatever param.json declares, and a declaration with nothing in it: the output is not
			// put into the fast mode at all (Crux2's and OGBox's pair of switches).
			const bool set = setenv(kNoHighFrameRate, "1", 1) == 0 && setenv(kParamJson, "/dev/null", 1) == 0;
			r.asked = false;
			r.declared = false;
			r.attribute3 = 0;
			r.declaration[0] = '\0';
			ps5::bootlog::Line("display: 60 Hz, as set in %s: 120 Hz is not asked for (%s)", why,
							   set ? "PS5_VIDEOOUT_59HZ=1, PS5_VIDEOOUT_PARAM_JSON=/dev/null" : "the driver's switches could NOT be set");
			if (vrr)
				ps5::bootlog::Line("display: Variable Refresh Rate (VRR) is enabled but applies at 120 Hz only: not asked for");
			return;
		}

		std::snprintf(r.declaration, sizeof(r.declaration), "%s/sce_sys/param.json", titleFolder);
		bool there = false;
		r.declared = ReadDeclaration(r.declaration, r.attribute3, there);
		if (there && setenv(kParamJson, r.declaration, 1) == 0)
		{
			r.asked = true;
			ps5::bootlog::Line("display: 120 Hz is asked for (%s); the driver reads the title's declaration from %s (attribute3 0x%lx: "
							   "120 Hz %s)",
							   why, r.declaration, r.attribute3, r.declared ? "declared" : "NOT declared, so the driver keeps 59.94 Hz");
		}
		else
		{
			// As OGBox and Crux2: the driver still looks in /app0 by itself.
			r.asked = true;
			ps5::bootlog::Line("display: 120 Hz cannot be pointed at the title's declaration (%s): the driver looks in /app0 by itself",
							   there ? "PS5_VIDEOOUT_PARAM_JSON could not be set" : "the title folder has no sce_sys/param.json");
			std::snprintf(r.declaration, sizeof(r.declaration), "/app0/sce_sys/param.json");
			r.declared = ReadDeclaration(r.declaration, r.attribute3, there);
		}
		if (vrr)
		{
			r.vrrAsked = setenv(kVrr, "1", 1) == 0;
			ps5::bootlog::Line("display: variable refresh is asked for (Graphics > Variable Refresh Rate (VRR))%s",
							   r.vrrAsked ? "" : ": PS5_VIDEOOUT_VRR could NOT be set");
		}
	}

	const RefreshReport& Refresh()
	{
		return s_report;
	}

	void NoteSurfaceRate(bool offered120, uint32_t millihertz)
	{
		s_report.offered = offered120;
		s_report.surfaceMillihertz = millihertz;
	}

	double DisplayHz()
	{
		const uint32_t mhz = s_report.surfaceMillihertz ? s_report.surfaceMillihertz : kRefresh60Millihertz;
		return mhz / 1000.0;
	}

	void LogRefresh(const char* prefix)
	{
		const RefreshReport& r = s_report;
		ps5::bootlog::Line("%s: refresh rate: 120 Hz %s; declared %s (%s, attribute3 0x%lx); granted %s; the display runs at %u.%02u Hz; "
						   "VRR %s",
						   prefix, r.asked ? "asked for" : "not asked for", r.declared ? "yes" : "no",
						   r.declaration[0] ? r.declaration : "no declaration given", r.attribute3,
						   r.Granted() ? "yes" : (r.asked ? "no (59.94 Hz)" : "not asked"), r.surfaceMillihertz / 1000,
						   (r.surfaceMillihertz % 1000) / 10, r.Vrr());
	}

	int SetGuestPacing(double guestHz)
	{
		const std::lock_guard<std::mutex> lock(s_pacingLock);
		const FlipPlan plan = PlanFlipRate(s_report.surfaceMillihertz, guestHz);
		if (plan.flipRate == s_report.flipRate)
			return 0;
		if (!wsi_videoout_set_flip_rate)
		{
			ps5::bootlog::Line("pacing: the driver has no wsi_videoout_set_flip_rate: each flip shows from the next refresh");
			return -1;
		}
		const int answer = wsi_videoout_set_flip_rate(plan.flipRate);
		if (answer == 0)
			s_report.flipRate = plan.flipRate;
		char how[96];
		if (guestHz <= 1.0)
			std::snprintf(how, sizeof(how), "no guest, a new frame may show at each refresh");
		else if (!plan.fits)
			std::snprintf(how, sizeof(how), "the rates do not fit, each frame shows from the next refresh");
		else
			std::snprintf(how, sizeof(how), "each frame held for %u refresh%s", plan.refreshesPerFrame, plan.refreshesPerFrame == 1 ? "" : "es");
		ps5::bootlog::Line("pacing: guest %.3f Hz on a %u.%02u Hz display: %s (flip rate %d)%s", guestHz, s_report.surfaceMillihertz / 1000,
						   (s_report.surfaceMillihertz % 1000) / 10, how, plan.flipRate, answer == 0 ? "" : ": VideoOut did not take it");
		return answer;
	}
}
