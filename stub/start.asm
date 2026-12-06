; SPDX-License-Identifier: GPL-2.0-or-later
;
; Stub entry. The driver loads the image, sets CPSR to ARM state, System
; mode, IRQ/FIQ masked, and resumes at _start on every op. This file sets
; the mode and SP itself, zeroes .bss, calls stub_main, and parks at
; stub_done. The driver waits on mailbox.magic, not on this label; the
; label is a known PC for diagnostics.
;
; SP is set here, not by the driver, on every entry (bench B2, 2026-12-06):
; - the driver halts each op on the magic write, inside stub_main's frame,
;   so an SP carried across ops sank 24 bytes per op into staging;
; - halted in Supervisor mode, OpenOCD wrote the driver's System-mode SP
;   into the wrong bank, and the stub ran on the firmware's SP (a flash
;   address): the first pop branched to flash data, an illegal-address
;   reset (SYSESR.ILLADR).

	.global	_start
	.global	stub_done
	.global	stub_main
	.global	__bss_start
	.global	__bss_end
	.global	f05_psa_loop
	.global	f05_spin

	.text
	.state32

_start:
	MSR	CPSR_c, #0xDF		; System mode, IRQ/FIQ masked, ARM state
	LDR	sp, stack_top		; F05_STACK_TOP (f05_abi.h)
	LDR	r0, bss_lo
	LDR	r1, bss_hi
	MOV	r2, #0
zero_bss:
	CMP	r0, r1
	STRLO	r2, [r0], #4		; RAM (.bss)
	BLO	zero_bss
	BL	stub_main
stub_done:
	B	stub_done

bss_lo:	.word	__bss_start
bss_hi:	.word	__bss_end
stack_top:	.word	0x00207FE0	; F05_STACK_TOP, f05_abi.h

; uint32_t f05_psa_loop(uint32_t seed, uint32_t addr, uint32_t nwords)
;
; Hardware PSA over nwords (> 0) 32-bit words at addr. SPNU189H §8.1: the
; PSA folds in every CPU data read, so between enabling and disabling it
; the only data accesses are the flash loads. Every constant is in a
; register first, and nothing touches the stack while it is enabled.
; Sequence as in SPNA091A §3.2-§3.3: enable, write the seed, disable;
; then enable, read, disable, and read CPUPSA (SPNU189H §9.22). PSADIS is
; PSAENABLE bit 0, 0 = enabled (SPNU189H §9.23).

f05_psa_loop:
	STMFD	sp!, {r4, r5}
	LDR	r3, psa_regs		; CPUPSA, 0xFFFFFF40; PSAENABLE is +0x10
	MOV	r4, #0
	MOV	r5, #1
	STR	r4, [r3, #0x10]		; SPNU189H §9.23: PSADIS = 0
	STR	r0, [r3]		; SPNU189H §9.22: CPUPSA = seed
	STR	r5, [r3, #0x10]		; SPNU189H §9.23: PSADIS = 1
	STR	r4, [r3, #0x10]		; SPNU189H §9.23: PSADIS = 0
psa_next:
	LDR	r12, [r1], #4
	SUBS	r2, r2, #1
	BNE	psa_next
	STR	r5, [r3, #0x10]		; SPNU189H §9.23: PSADIS = 1
	LDR	r0, [r3]		; signature
	LDMFD	sp!, {r4, r5}
	BX	lr

psa_regs:	.word	0xFFFFFF40

; void f05_spin(uint32_t n)
;
; Count n (> 0) down to zero: one SUBS and one taken BNE per loop. Used by
; OP_CLOCK to time SYSCLK against the host clock (bench B1-10).

f05_spin:
	SUBS	r0, r0, #1
	BNE	f05_spin
	BX	lr
