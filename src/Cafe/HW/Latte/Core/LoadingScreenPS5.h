// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the loading screen of a title's stored shaders shows (LatteShaderCache.cpp), for the frontend to
// draw in Cemu's place, in the same ImGui frame of the TV picture. Without a hook the screen is Cemu's own.
#pragma once

#include <imgui.h>

struct PS5LoadingScreen
{
	enum class Stage
	{
		LoadingShaders,
		CompilingShaders,
		LoadingPipelines,
		Done, // the pictures before the title's own first one
	};
	Stage stage = Stage::Done;
	uint32 loaded = 0, total = 0;
	sint32 vertexShaders = 0, pixelShaders = 0, geometryShaders = 0;
	ImTextureID picture = nullptr; // the title's boot picture, its last line first; null when it has none
};

struct PS5LoadingHook
{
	void (*prepare)(int height); // before the ImGui frame, so that its letters are there from the first picture
	bool (*draw)(const PS5LoadingScreen& screen); // whether it is moving: soon again, please; when all is loaded, before the title goes on
	void (*over)(ImTextureID picture); // over the title's first pictures on the TV: the way into them
};
extern PS5LoadingHook g_ps5LoadingHook;

// The loading screen's `over`, in the TV's ImGui frame (LatteRenderTarget.cpp).
void LatteShaderCache_ps5OverPicture();
