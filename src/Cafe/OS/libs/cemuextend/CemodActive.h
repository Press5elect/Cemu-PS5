// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The one check in front of every .cemod hook in Cemu's core. It is set before the title's first instruction runs, when
// a .cemod mod is turned on, allowed and good, and taken back once the title's threads are gone.
#pragma once

extern bool g_cemodActive;
