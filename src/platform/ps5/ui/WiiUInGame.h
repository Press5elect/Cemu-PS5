// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the In-Game Menu and the software keyboard in the Wii U Menu's look. Called by DrawInGameMenu,
// DrawInGameMessage and DrawGameKeyboard when the palette is one of theirs.
#pragma once

#include "ui/ControllerArt.h"
#include "ui/InGameMenu.h"
#include "ui/Widgets.h"

#include <functional>
#include <string>

namespace ps5::ui
{
	struct GameKeyboardView;

	// The screen while a game's stored shaders load, after the launcher's Starting screen, up to the game's first picture.
	struct LoadingView
	{
		const char* game = "";
		const char* doing = "";			// Cemu's words for the stage; "" when all is loaded (then "Starting...")
		unsigned loaded = 0, total = 0; // of that stage; no bar without a total
		int vertexShaders = 0, pixelShaders = 0, geometryShaders = 0;
		ImTextureID picture = nullptr; // the game's boot picture, 16:9; null when it has none
		bool lastLineFirst = false;	   // how the picture's lines are stored
		float time = 0.f;			   // seconds, for the shapes behind
		bool reducedMotion = false;
		float shown = 1.f; // it fades in from black, 0 to 1
		float into = 0.f;  // all is loaded: the picture grows to the whole screen, 0 to 1
	};
	void DrawLoadingScreen(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const LoadingView& view);
	// The last of that screen over the game's first pictures: the picture on the whole screen, or black without one.
	void DrawBootPicture(ImDrawList* dl, float width, float height, ImTextureID picture, bool lastLineFirst, float alpha);

	// Who plays and with what, for a few seconds as a game starts (Interface > Notifications > Controller profiles).
	struct GameStartView
	{
		struct Player
		{
			int number = 1;
			HeldArt held = HeldArt::GamePad; // its picture
			const char* controller = ""; // the emulated controller's name
			const char* profile = "";	   // "" for none with a name of its own
		};
		static constexpr int kPlayers = 8;
		const char* name = ""; // the Mii's
		Player player[kPlayers];
		int players = 0;
		bool atCentre = false, atRight = false, atBottom = false; // where notifications are shown
		float below = 0.f; // logical pixels of Cemu's overlay in the same corner
		bool reducedMotion = false;
	};
	constexpr float kGameStartSeconds = 5.f;
	void DrawGameStart(ImDrawList* dl, ImFont* text, float width, float height, const GameStartView& view, float seconds);

	// Save States, the body of the page: the slots, three beside each other, each with its picture; at the title's right
	// the game's name and what its states take. `y`: how far down everything is moved. `point`: a slot's place, for the cursor.
	void DrawStateSlots(const Ctx& c, float y, const StateSlot* slots, int focus, const std::string& game, const std::string& space, const std::function<void(const Rect&, int)>& point);
	void DrawWiiUInGameMenu(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const InGameMenu::View& view);
	void DrawWiiUInGameMessage(ImDrawList* dl, ImFont* text, float width, float height, const char* message, float left);
	void DrawWiiUGameKeyboard(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const GameKeyboardView& view);
}
