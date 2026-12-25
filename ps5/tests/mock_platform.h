// Cemu-PS5 - the platform layer's calls on Linux, for the host tests (mock_platform.cpp).
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#pragma once

#include <cstddef>
#include <cstdint>

struct MockCounts
{
	uint64_t reserves, commits, decommits, units_backed, units_released;
};

// The next reservation is placed here, whatever its hint (a GPU window, to see it refused).
void mock_place_next(uintptr_t address);
// A hint whose space is taken: refused, and the range placed in the view area (the platform layer's
// ps5p_reserve_placed; the default), or moved up to the first free space above it that fits (the
// kernel's own rule, PS5_PayloadSDK platform/docs/PROBE.md "Virtual space").
enum class MockHints { PlacedElsewhere, MovedUp };
void mock_hints(MockHints model);
// What ps5_heap_stats reports as the heap's range (0, 0: not reserved yet).
void mock_heap_range(uintptr_t base, std::size_t bytes);
// The next commit backs this many new units, then fails (the layer out of direct memory).
void mock_fail_commit_after(long units);
// The decommit after this many calls fails.
void mock_fail_decommit_after(long calls);
MockCounts mock_counts();
