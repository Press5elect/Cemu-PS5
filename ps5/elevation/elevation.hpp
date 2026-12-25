/*
 * ps5-native-app-boilerplate - Application-side elevation API.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-FileCopyrightText: 2026 Press5elect
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Additional terms (GPL-3.0 section 7(b)): keep the attributions "Crux2 by Press5elect" (this file comes
 * from Crux2, Press5elect/Crux2) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 *
 * Cemu-PS5: Crux2's elevation client (the 16-try connect retry) with OGBox's StepFn boot-log
 * callback, and this title's ID (PPSA99250). The notify-relay source is carried but not used.
 */
#pragma once

#include "protocol.hpp"

namespace elevation
{
// Call during single-threaded startup, before creating workers or opening files
// outside the sandbox. Only Status::ok (or ok_unbalanced) permits continuing with elevated work.
// Each call launches one bundled helper; no persistent service is installed.
// step, when given, is told each step as it is taken (a line of text, with ctx), so the boot log
// can say how far the request got. It is called before any thread exists: it must only keep the
// line (the log is not open yet). (OGBox 0.1.x's StepFn.)
using StepFn = void (*)(void *ctx, const char *line);
[[nodiscard]] Status request(Capability capability,
                             const char *helper_path = "/app0/sandbox-elevator.elf", StepFn step = nullptr,
                             void *ctx = nullptr) noexcept;
// How many connections to the payload loader the last request() made (0: none was made). A loader
// that is not listening yet is asked again for a few seconds, so more than one means it came late,
// or, at the limit, never answered.
[[nodiscard]] int attempts() noexcept;
} // namespace elevation
