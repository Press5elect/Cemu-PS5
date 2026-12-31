// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the loading screen of a game's stored shaders. See LoadingScreen.h.

#include "frontend/LoadingScreen.h"

#include "phone/PhoneGamePad.h"
#include "ui/InGameMenu.h"
#include "ui/WiiUInGame.h"

#include "Cafe/HW/Latte/Core/LoadingScreenPS5.h"
#include "imgui/imgui_extension.h"

#include <algorithm>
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
		// The way into the game, on the GPU thread. Each part's time goes on with the pictures shown, by no more than
		// this for one: pictures that come late (a game's first ones do) slow it down and do not cut it short.
		struct Part
		{
			float time = 0.f;
			Clock::time_point last;
			float Next()
			{
				const auto now = Clock::now();
				if (last != Clock::time_point{})
					time += std::min(std::chrono::duration<float>(now - last).count(), 0.035f);
				last = now;
				return time;
			}
		};
		Part s_shown, s_done, s_playing; // from the first picture, from all loaded, from the game's first picture
		constexpr float kFadeIn = 0.35f, kStarting = 0.25f, kInto = 0.6f, kOver = 0.4f; // in seconds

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

		bool Draw(const PS5LoadingScreen& screen)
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
			view.shown = std::min(s_shown.Next() / kFadeIn, 1.f);
			if (screen.stage == PS5LoadingScreen::Stage::Done && view.shown >= 1.f)
				view.into = std::clamp((s_done.Next() - kStarting) / kInto, 0.f, 1.f);
			// From its first picture: what the display gets before it is black, and a real GamePad keeps the frontend's last meanwhile.
			ps5::phone::MirrorScreen(ps5::phone::Mirror::On);
			ps5::ui::DrawLoadingScreen(ImGui::GetBackgroundDrawList(), text ? text : ImGui::GetFont(), large, size.x, size.y, view);
			// The last one is the game's picture alone, over the whole screen: a real GamePad keeps it until the game sends its own.
			if (screen.stage == PS5LoadingScreen::Stage::Done && view.shown >= 1.f && view.into >= 1.f)
				ps5::phone::MirrorScreen(ps5::phone::Mirror::Once);
			return view.shown < 1.f || (screen.stage == PS5LoadingScreen::Stage::Done && view.into < 1.f);
		}

		void Over(ImTextureID picture)
		{
			if (s_playing.time >= kOver)
				return;
			const float left = 1.f - s_playing.Next() / kOver;
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			if (left > 0.f)
				ps5::ui::DrawBootPicture(ImGui::GetBackgroundDrawList(), size.x, size.y, picture, true, left);
		}
	}

	void UseLoadingScreen(const std::string& game, bool reducedMotion)
	{
		s_game = game;
		s_reducedMotion = reducedMotion;
		s_from = Clock::now();
		s_shown = s_done = s_playing = {};
		g_ps5LoadingHook = {Prepare, Draw, Over};
	}

	void EndLoadingScreen()
	{
		g_ps5LoadingHook = {};
		ps5::phone::MirrorScreen(ps5::phone::Mirror::Off);
	}
}
