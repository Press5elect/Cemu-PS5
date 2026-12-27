/* Cemu-PS5 .cemod test - SPDX-FileCopyrightText: 2026 Press5elect - SPDX-License-Identifier: GPL-3.0-or-later */
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS
{
	. = 0x02000000;
	.text : { *(.text*) } :text
	.rodata : { *(.rodata*) *(.sdata2*) } :text
	. = ALIGN(0x1000);
	.data : { *(.data*) *(.sdata*) LONG(1) } :data
	.bss : { *(.sbss*) *(.bss*) *(COMMON) } :data
	/DISCARD/ : { *(.comment) *(.eh_frame*) *(.gnu.attributes) }
}
