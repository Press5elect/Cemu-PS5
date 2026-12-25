// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the PC headless driver's stand-ins for what Cemu's core takes from its frontend: the
// WindowSystem (gui/interface/WindowSystem.h, wxWidgets' on the PC) and src/main.cpp's two globals.
// No window, no input; error dialogs go to standard error.

#include "WindowSystem.h"

#include <atomic>
#include <cstdio>

std::atomic_bool g_isGPUInitFinished = false;

void requireConsole()
{
}

namespace
{
	WindowSystem::WindowInfo s_windowInfo;
}

int g_hostOutputWidth = 1280, g_hostOutputHeight = 720; // --output

void WindowSystem::ShowErrorDialog(std::string_view message, std::string_view title, std::optional<ErrorCategory>)
{
	std::fprintf(stderr, "error dialog: %.*s: %.*s\n", static_cast<int>(title.size()), title.data(), static_cast<int>(message.size()),
				 message.data());
}

void WindowSystem::Create()
{
	s_windowInfo.width = s_windowInfo.phys_width = g_hostOutputWidth;
	s_windowInfo.height = s_windowInfo.phys_height = g_hostOutputHeight;
}

WindowSystem::WindowInfo& WindowSystem::GetWindowInfo()
{
	return s_windowInfo;
}

void WindowSystem::UpdateWindowTitles(bool, bool, double) {}
void WindowSystem::GetWindowSize(int& w, int& h)
{
	w = g_hostOutputWidth;
	h = g_hostOutputHeight;
}
void WindowSystem::GetPadWindowSize(int& w, int& h)
{
	w = h = 0;
}
void WindowSystem::GetWindowPhysSize(int& w, int& h)
{
	w = g_hostOutputWidth;
	h = g_hostOutputHeight;
}
void WindowSystem::GetPadWindowPhysSize(int& w, int& h)
{
	w = h = 0;
}
double WindowSystem::GetWindowDPIScale()
{
	return g_hostOutputHeight / 720.0; // WindowSystemPS5.cpp's rule
}
double WindowSystem::GetPadDPIScale()
{
	return g_hostOutputHeight / 720.0;
}
bool WindowSystem::IsPadWindowOpen()
{
	return false;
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
	return std::to_string(key);
}
bool WindowSystem::InputConfigWindowHasFocus()
{
	return false;
}
void WindowSystem::NotifyGameLoaded() {}
void WindowSystem::NotifyGameExited() {}
void WindowSystem::RefreshGameList() {}
bool WindowSystem::IsFullScreen()
{
	return false;
}
void WindowSystem::CaptureInput(const ControllerState&, const ControllerState&) {}
