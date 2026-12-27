// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// PS5: which .cemod mod's code a guest thread is in. It goes with the guest thread, not with the host thread that runs
// it: a mod's function can wait, and the core then runs another guest thread, which must not count as the mod.
// coreinit_Thread.cpp puts it away and back at a thread switch, only while a .cemod mod is used.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>

struct WupsOwnerToken
{
	std::uint64_t owner{};
	std::uint32_t generation{};

	[[nodiscard]] bool operator==(const WupsOwnerToken&) const = default;
};

struct CemodThreadState
{
	std::optional<WupsOwnerToken> scope;	 // the innermost call into a plugin
	std::optional<WupsOwnerToken> scheduled; // the plugin that made this thread
	std::optional<WupsOwnerToken> dispatch;	 // the plugin whose call is answered now
	const void* runtime{};
	const void* service{};
};

// The one of the thread that runs. Not kept across a call that can switch threads: ask again.
CemodThreadState& CemodThread_Current();

// True when the caller is a guest thread, which let the others run once.
bool CemodThread_Yield();

// Waits until `done`. A guest thread lets the other guest threads run meanwhile: what it waits for can be one of them,
// on this same core. With no scheduler what is still counted belongs to threads that are gone, and the wait ends.
template<typename Done>
void CemodThread_Wait(std::condition_variable& changed, std::unique_lock<std::mutex>& lock, const Done& done)
{
	while (!done())
	{
		lock.unlock();
		const bool yielded = CemodThread_Yield();
		lock.lock();
		if (!yielded)
		{
			changed.wait_for(lock, std::chrono::seconds(1), done);
			return;
		}
	}
}
