/* Cemu-PS5 .cemod test - SPDX-FileCopyrightText: 2026 Press5elect - SPDX-License-Identifier: GPL-3.0-or-later
   The code is at 0: the relocations that name its section are then the same however the symbol's own value is counted. */
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); dynamic PT_DYNAMIC FLAGS(6); }
SECTIONS
{
	. = 0;
	.text : { *(.text*) } :text
	.rodata : { *(.rodata*) *(.sdata2*) } :text
	.cemod.bootstrap : ALIGN(4) { KEEP(*(.cemod.bootstrap)) } :text
	.dynsym : { *(.dynsym) } :text
	.dynstr : { *(.dynstr) } :text
	.hash : { *(.hash) } :text
	.rela.dyn : { *(.rela*) } :text
	. = ALIGN(0x1000);
	.dynamic : { *(.dynamic) } :data :dynamic
	.data : { *(.data*) *(.sdata*) *(.got*) } :data
	.bss : { *(.sbss*) *(.bss*) *(COMMON) } :data
	/DISCARD/ : { *(.comment) *(.eh_frame*) *(.gnu.attributes) }
}
