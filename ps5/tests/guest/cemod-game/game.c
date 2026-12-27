// Cemu-PS5 .cemod test - the "game" (run-cemod-test.py): it says what two of its functions and two of the
// system's return, a line now and then, while it shows pictures. The mods beside it change those.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include <coreinit/debug.h>
#include <coreinit/dynload.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <malloc.h>
#include <string.h>

#include "game.h"

static const struct GameApi s_api = {OSReport, OSDynLoad_Acquire, OSDynLoad_FindExport};

// trusted.c takes this one over at its first instruction
__attribute__((noinline, noclone, section(".text.game_value"))) int game_value(int n, const struct GameApi* api)
{
	__asm__ volatile("nop");
	return n * 2 + (api ? 1 : 0);
}

int main(int argc, char** argv)
{
	int frames = 60;
	OSReport("cemod-game: begin\n");
	GX2Init(NULL);
	uint32_t size = 0, unused = 0;
	GX2CalcTVSize(GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &size, &unused);
	void* tv = memalign(GX2_SCAN_BUFFER_ALIGNMENT, size);
	memset(tv, 0, size);
	GX2Invalidate(GX2_INVALIDATE_MODE_CPU, tv, size);
	GX2SetTVBuffer(tv, size, GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
	GX2SetSwapInterval(1);
	GX2ContextState* context = memalign(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
	GX2SetupContextStateEx(context, TRUE);
	static GX2ColorBuffer picture;
	picture.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	picture.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	picture.surface.width = 1280;
	picture.surface.height = 720;
	picture.surface.depth = 1;
	picture.surface.mipLevels = 1;
	picture.surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	picture.surface.tileMode = GX2_TILE_MODE_DEFAULT;
	picture.viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&picture.surface);
	picture.surface.image = memalign(picture.surface.alignment, picture.surface.imageSize);
	GX2InitColorBufferRegs(&picture);
	for (int frame = 0; frame < frames; frame++)
	{
		if (frame % 20 == 0)
			OSReport("cemod-game: frame %d: value %d, time before the epoch: %d\n", frame, game_value(frame, &s_api), OSGetTime() < 0);
		GX2ClearColor(&picture, 0.2f, 0.4f, 0.6f, 1.f);
		GX2SetContextState(context);
		GX2CopyColorBufferToScanBuffer(&picture, GX2_SCAN_TARGET_TV);
		GX2SwapScanBuffers();
		GX2Flush();
		GX2WaitForVsync();
	}
	GX2DrawDone();
	GX2Shutdown();
	OSReport("cemod-game: end\n");
	return 0;
}
