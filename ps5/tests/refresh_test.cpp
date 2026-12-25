// Cemu-PS5 - the display's refresh rate on the PC: the declaration as the driver reads it, and how a
// guest's frames are paced (src/platform/ps5/vulkan/Refresh.h, its inline part).
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What is checked: param.json's attribute3 is read as PS5_Mesa's wsi_common_videoout.c reads it (the
// first "attribute3", decimal or 0x, bit 0x40), including this title's own ps5/sce_sys/param.json; the
// flip plan holds a 59.94 Hz guest for two refreshes at 119.88 Hz and one at 59.94 Hz, as Crux2's
// PS5Pacing::PlanFor does, and leaves rates that do not fit at one refresh.
#include "host_check.h"
#include "vulkan/Refresh.h"

#include <fstream>
#include <sstream>
#include <string>

using namespace ps5::vulkan;

int main(int argc, char** argv)
{
	unsigned long a3 = 0;
	CHECK(DeclaresHighFrameRate("{\"attribute3\": 524352}", &a3) && a3 == 0x80040, "decimal 0x80040 declares (0x%lx)", a3);
	CHECK(DeclaresHighFrameRate("{\"attribute3\":0x40}", &a3) && a3 == 0x40, "hexadecimal 0x40 declares");
	CHECK(!DeclaresHighFrameRate("{\"attribute3\": 524288}", &a3) && a3 == 0x80000, "0x80000 alone does not declare");
	CHECK(!DeclaresHighFrameRate("{\"attribute\": 64}", &a3) && a3 == 0, "no attribute3: nothing declared");
	CHECK(!DeclaresHighFrameRate("", &a3), "an empty file (/dev/null) declares nothing");
	CHECK(!DeclaresHighFrameRate(nullptr, &a3), "no file declares nothing");
	CHECK(DeclaresHighFrameRate("{\"attribute3\": 64, \"attribute3\": 0}"), "the first attribute3 counts, as the driver reads it");

	if (argc > 1)
	{
		std::ifstream file(argv[1]);
		std::stringstream text;
		text << file.rdbuf();
		CHECK(DeclaresHighFrameRate(text.str().c_str(), &a3), "%s declares 120 Hz (attribute3 0x%lx)", argv[1], a3);
	}

	FlipPlan p = PlanFlipRate(kRefresh120Millihertz, 59.94);
	CHECK(p.fits && p.refreshesPerFrame == 2 && p.flipRate == 1, "59.94 Hz guest at 119.88 Hz: 2 refreshes, flip rate 1 (%u, %d)",
		  p.refreshesPerFrame, p.flipRate);
	p = PlanFlipRate(kRefresh60Millihertz, 59.94);
	CHECK(p.fits && p.refreshesPerFrame == 1 && p.flipRate == 0, "59.94 Hz guest at 59.94 Hz: 1 refresh");
	p = PlanFlipRate(kRefresh120Millihertz, 60.0);
	CHECK(p.fits && p.flipRate == 1, "60 Hz guest at 119.88 Hz: 2 refreshes");
	p = PlanFlipRate(kRefresh120Millihertz, 40.0);
	CHECK(p.fits && p.refreshesPerFrame == 3 && p.flipRate == 2, "40 Hz at 119.88 Hz: 3 refreshes");
	p = PlanFlipRate(kRefresh120Millihertz, 50.0);
	CHECK(!p.fits && p.flipRate == 0, "50 Hz at 119.88 Hz does not fit: one refresh");
	p = PlanFlipRate(kRefresh60Millihertz, 50.0);
	CHECK(!p.fits && p.flipRate == 0, "50 Hz at 59.94 Hz does not fit");
	p = PlanFlipRate(kRefresh120Millihertz, 0.0);
	CHECK(!p.fits && p.flipRate == 0, "no guest: one refresh");
	p = PlanFlipRate(0, 59.94);
	CHECK(!p.fits && p.flipRate == 0, "no surface yet: nothing held");
	p = PlanFlipRate(kRefresh120Millihertz, 20.0);
	CHECK(!p.fits && p.flipRate == 0, "6 refreshes a frame is beyond VideoOut's flip rates");
	return CheckSummary("refresh");
}
