// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the loading screen of a game's stored shaders. See LoadingScreen.h.

#include "frontend/LoadingScreen.h"

#include "ui/InGameMenu.h"
#include "ui/WiiUInGame.h"

#include "Cafe/HW/Latte/Core/LoadingScreenPS5.h"
#include "imgui/imgui_extension.h"

#include <chrono>
#include <cmath>

namespace ps5::frontend
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		std::string s_game;
		bool s_reducedMotion = false;
		Clock::time_point s_from;

		ImFont* Letters(float logical, float height)
		{
			return ImGui_GetInterfaceFont(std::round(logical * height / 1080.f));
		}

		const char* Doing(PS5LoadingScreen::Stage stage) // Cemu's own words
		{
			switch (stage)
			{
			case PS5LoadingScreen::Stage::LoadingShaders: return "Loading cached shaders...";
			case PS5LoadingScreen::Stage::CompilingShaders: return "Compiling cached shaders...";
			case PS5LoadingScreen::Stage::LoadingPipelines: return "Loading cached pipelines...";
			case PS5LoadingScreen::Stage::Done: break;
			}
			return "";
		}

		// Both on the GPU thread.
		void Prepare(int height)
		{
			(void)Letters(ps5::ui::kGameTextFont, static_cast<float>(height));
			(void)Letters(ps5::ui::kGameLargeFont, static_cast<float>(height));
		}

		void Draw(const PS5LoadingScreen& screen)
		{
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			ImFont* const text = Letters(ps5::ui::kGameTextFont, size.y);
			ImFont* const large = Letters(ps5::ui::kGameLargeFont, size.y);
			ps5::ui::LoadingView view;
			view.game = s_game.c_str();
			view.doing = Doing(screen.stage);
			view.loaded = screen.loaded;
			view.total = screen.total;
			view.vertexShaders = screen.vertexShaders;
			view.pixelShaders = screen.pixelShaders;
			view.geometryShaders = screen.geometryShaders;
			view.picture = screen.picture;
			view.lastLineFirst = true;
			view.time = std::chrono::duration<float>(Clock::now() - s_from).count();
			view.reducedMotion = s_reducedMotion;
			ps5::ui::DrawLoadingScreen(ImGui::GetBackgroundDrawList(), text ? text : ImGui::GetFont(), large, size.x, size.y, view);
		}
	}

	void UseLoadingScreen(const std::string& game, bool reducedMotion)
	{
		s_game = game;
		s_reducedMotion = reducedMotion;
		s_from = Clock::now();
		g_ps5LoadingHook = {Prepare, Draw};
	}

	void EndLoadingScreen()
	{
		g_ps5LoadingHook = {};
	}
}
