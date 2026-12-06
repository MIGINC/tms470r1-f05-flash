/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Stub-side pure logic: descriptor checks, the key-row clamp and the
 * software PSA. No register access. Builds with armcl for the target and
 * with the host compiler for tests/test_stub_logic.c.
 */
#ifndef F05_LOGIC_H
#define F05_LOGIC_H

#include <stdint.h>
#include "f05_abi.h"

/* 1 if `d` is acceptable for a part with `fm_n_banks` banks: addr and
 * len word-aligned, len > 0, bank < fm_n_banks (and < 8), bse != 0, and
 * addr + len does not wrap. 0 otherwise. */
int f05_desc_ok(const struct f05_desc *d, uint32_t fm_n_banks);

/* `words[0..n-1]` are destined for addresses addr, addr+4, ... Each word
 * inside a guard range ({base,len}, len 0 = unused) is replaced with
 * 0xFFFFFFFF unless `allow` is non-zero. Returns how many non-blank words
 * were replaced (0 with `allow` set). */
uint32_t f05_clamp(const uint32_t guard[2][2], uint32_t addr,
		   uint32_t *words, uint32_t n, int allow);

/* 1 if the word at `addr` lies in a guard range. */
int f05_guarded(const uint32_t guard[2][2], uint32_t addr);

/* One step of the PSA shift register (SPNU501H App. D). */
uint32_t f05_psa_step(uint32_t sig, uint32_t word);

/* Reads one 32-bit word from the target address. On the target this is a
 * plain volatile load; on the host a test double. */
typedef uint32_t (*f05_read_fn)(uint32_t addr);

/* PSA over `len` bytes from `addr` (whole words only), starting at
 * `seed`. If `guard` is non-NULL, words inside a guard range are
 * skipped and the signature carries across the gap. */
uint32_t f05_psa_range(uint32_t seed, f05_read_fn rd, uint32_t addr,
		       uint32_t len, const uint32_t guard[2][2]);

#endif
