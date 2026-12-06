/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * armlnk command file for the F05 stub. No TI runtime library, no C
 * auto-initialisation: initialised data is part of the loaded image and
 * start.asm zeroes .bss. The STUB region ends at the mailbox
 * (F05_MAILBOX, 0x00202040), so an oversized image fails the link.
 */
/* _start, not _c_int00: there is no RTS boot (diag 10063 is suppressed
 * in build-armcl.sh for this reason). */
--entry_point=_start
--ram_model
--unused_section_elimination=on

MEMORY
{
	STUB (RWX) : origin = 0x00200040, length = 0x00002000
}

SECTIONS
{
	.text   : { start.obj(.text) *(.text) } > STUB
	.const  : > STUB
	.rodata : > STUB
	.data   : > STUB
	.bss    : > STUB, RUN_START(__bss_start), RUN_END(__bss_end)
}
