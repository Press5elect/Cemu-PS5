// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's WindowSystem (gui/interface/WindowSystem.h) for the console, in place of the
// wxWidgets one (gui/wxgui/wxWindowSystem.cpp). There are no windows: one display, through
// VK_KHR_display (ps5-homebrew vulkan-on-radv reference), backend PS5Display, the size of the mode
// Graphics > Display Resolution chose (3840x2160 unless set otherwise). No keyboard.
// The GamePad view and the dialogs come with the frontend (M2/M3/M8); until then error dialogs
// go to the boot log.

#include "WindowSystem.h"

#include "frontend/WindowSystemPS5.h"

#include "diag/bootlog.h"

#include <string>

namespace
{
	WindowSystem::WindowInfo s_windowInfo;
	int s_width = 3840;
	int s_height = 2160;

	// Cemu's text over a game is sized for its window on a desk, 1280x720 when it opens (MainWindow.cpp).
	// The TV's picture is that window here, seen from the sofa: the text keeps its share of the height.
	double OutputScale(int height)
	{
		return height > 720 ? height / 720.0 : 1.0;
	}
}

namespace ps5::frontend
{
	void SetOutputSize(int width, int height)
	{
		s_width = width;
		s_height = height;
		s_windowInfo.width = s_windowInfo.phys_width = width;
		s_windowInfo.height = s_windowInfo.phys_height = height;
		s_windowInfo.dpi_scale = s_windowInfo.pad_dpi_scale = OutputScale(height);
	}
}

void WindowSystem::ShowErrorDialog(std::string_view message, std::string_view title, std::optional<ErrorCategory>)
{
	ps5::bootlog::Line("error dialog: %.*s: %.*s", static_cast<int>(title.size()), title.data(),
					   static_cast<int>(message.size()), message.data());
}

void WindowSystem::Create()
{
	s_windowInfo.app_active = true;
	s_windowInfo.width = s_windowInfo.phys_width = s_width;
	s_windowInfo.height = s_windowInfo.phys_height = s_height;
	s_windowInfo.dpi_scale = s_windowInfo.pad_dpi_scale = OutputScale(s_height);
	s_windowInfo.pad_open = false;
	s_windowInfo.pad_width = s_windowInfo.phys_pad_width = 0;
	s_windowInfo.pad_height = s_windowInfo.phys_pad_height = 0;
	s_windowInfo.is_fullscreen = true;
	s_windowInfo.debugger_focused = false;
	s_windowInfo.window_main.backend = WindowHandleInfo::Backend::PS5Display;
	s_windowInfo.window_pad.backend = WindowHandleInfo::Backend::PS5Display;
	s_windowInfo.canvas_main.backend = WindowHandleInfo::Backend::PS5Display;
	s_windowInfo.canvas_pad.backend = WindowHandleInfo::Backend::PS5Display;
}

WindowSystem::WindowInfo& WindowSystem::GetWindowInfo()
{
	return s_windowInfo;
}

void WindowSystem::UpdateWindowTitles(bool, bool, double)
{
}

void WindowSystem::GetWindowSize(int& w, int& h)
{
	w = s_windowInfo.width;
	h = s_windowInfo.height;
}

void WindowSystem::GetPadWindowSize(int& w, int& h)
{
	w = s_windowInfo.pad_width;
	h = s_windowInfo.pad_height;
}

void WindowSystem::GetWindowPhysSize(int& w, int& h)
{
	w = s_windowInfo.phys_width;
	h = s_windowInfo.phys_height;
}

void WindowSystem::GetPadWindowPhysSize(int& w, int& h)
{
	w = s_windowInfo.phys_pad_width;
	h = s_windowInfo.phys_pad_height;
}

double WindowSystem::GetWindowDPIScale()
{
	return s_windowInfo.dpi_scale;
}

double WindowSystem::GetPadDPIScale()
{
	return s_windowInfo.pad_dpi_scale;
}

bool WindowSystem::IsPadWindowOpen()
{
	return s_windowInfo.pad_open;
}

bool WindowSystem::IsKeyDown(uint32)
{
	return false;
}

bool WindowSystem::IsKeyDown(PlatformKeyCodes)
{
	return false;
}

std::string WindowSystem::GetKeyCodeName(uint32 key)
{
	return "key " + std::to_string(key);
}

bool WindowSystem::InputConfigWindowHasFocus()
{
	return false;
}

void WindowSystem::NotifyGameLoaded()
{
	ps5::bootlog::Line("window system: a game was loaded");
}

void WindowSystem::NotifyGameExited()
{
	ps5::bootlog::Line("window system: the game exited");
}

void WindowSystem::RefreshGameList()
{
}

bool WindowSystem::IsFullScreen()
{
	return true;
}

void WindowSystem::CaptureInput(const ControllerState&, const ControllerState&)
{
}
