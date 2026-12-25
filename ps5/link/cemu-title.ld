/*
 * Cemu-PS5 - the title's linker script: PS5_Vulkan's PIE layout for titles that link RADV
 * (tooling/psbc/ps5-pie-unwind.ld, which includes tooling/native/ps5-pie.ld), plus the symbols
 * the title's own start and crash reporter read:
 *   __executable_start   the program's first byte (.text is at 0 in the PIE): crash reports give
 *                        addresses as program + offset (src/platform/ps5/diag/crash.cpp)
 *   __bss_start/__bss_end  the BSS the process start clears (src/platform/ps5/sys/crt.cpp)
 * ps5/tools/link-title.sh passes -L for both PS5_Vulkan folders so the INCLUDEs are found.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Press5elect
 * Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 */

INCLUDE ps5-pie-unwind.ld

PROVIDE_HIDDEN(__executable_start = ADDR(.text));
PROVIDE_HIDDEN(__bss_start = ADDR(.bss));
PROVIDE_HIDDEN(__bss_end = ADDR(.bss) + SIZEOF(.bss));
