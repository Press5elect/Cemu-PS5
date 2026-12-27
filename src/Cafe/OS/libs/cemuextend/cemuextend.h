// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: as cemuextend.cpp.

#pragma once

#include "Cafe/OS/RPL/COSModule.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

class ModExecutionContext;
class CemodRuntime;

namespace cemuextend_hle
{
	// The services of the CEX2 calls: read, write, inject, clipboard, capture, network, ui, microphone.
	constexpr std::uint32_t kCemodServiceMask = 0xffU;

	// A mod that is turned on and that the player allowed: the answer was for a file with this SHA-256.
	struct CemodToRun
	{
		std::filesystem::path path;
		std::string modId;
		std::string digest;
		std::uint32_t asks{};
		std::uint32_t extraMemory{};
	};

	// How it went at the last start.
	struct CemodResult
	{
		std::filesystem::path path;
		bool runs{};
		std::string message;
	};

	COSModule* GetModule();
	void ConfigureCex2HleAccess(ModExecutionContext& context);
	CemodRuntime& GetCemodRuntime();

	// A title's way through, in this order. SelectCemods comes before its memory is mapped and sets g_cemodActive; the
	// others are called only with it set.
	void SelectCemods(std::uint64_t titleId, std::vector<CemodToRun> mods);
	void LoadCemods();				// the executable is linked, no guest code has run
	void NotifyApplicationStarts(); // GX2Init: on the game's own thread, its heaps are ready
	void TickCemods();				// a frame
	void StopCemods();				// the title ends: before the scheduler does
	void ReleaseCemods();			// every guest thread is deleted
	void ForgetCemods();			// the title's modules are unloaded

	// A mod that stopped while the game ran (its own fault).
	void ReportCemod(std::string_view modId, std::string message);
	std::vector<CemodResult> CemodResults();
} // namespace cemuextend_hle
