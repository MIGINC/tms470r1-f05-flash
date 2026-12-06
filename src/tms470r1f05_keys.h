/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Key-row policy. Pure logic, no OpenOCD dependency.
 *
 * The four FMPKEY words (SPNU213B §3.4.2) live in a flash row. Programming
 * non-blank words there sets keys that every later erase or program must
 * match, so a stale or mistyped image can lock the part. By default the
 * driver clamps guard rows to 0xFFFFFFFF and warns. An operator can opt in
 * for one session with `keys_allow`, giving the four words; the image's
 * words must then equal them exactly, or the program is refused.
 */
#ifndef TMS470R1F05_KEYS_H
#define TMS470R1F05_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tms470r1f05_layout.h"

#define F05_KEY_WORDS 4

enum f05_key_verdict {
	F05_KEYS_OK,     /* write the guard row as the image has it */
	F05_KEYS_CLAMP,  /* write 0xFFFFFFFF there instead, and warn */
	F05_KEYS_REFUSE, /* refuse the whole program before any erase */
};

/* True if [addr, addr+len) touches any of the part's guard rows. */
bool f05_keys_overlap(const struct f05_part *p, uint32_t addr, uint32_t len);

/* The four big-endian words the image would write into guard row
 * `guard_idx`. `image` holds `image_len` bytes starting at device
 * address `image_base`; words outside the image read as 0xFFFFFFFF
 * (they will not be written, so the row stays blank there).
 * Returns 0, or -1 if guard_idx is unused or out of range. */
int f05_keys_from_image(const struct f05_part *p, int guard_idx,
			const uint8_t *image, uint32_t image_base,
			size_t image_len, uint32_t out[F05_KEY_WORDS]);

/* Decide what to do with one guard row.
 * `allowed` is the operator's keys_allow words, or NULL if not opted in.
 * - Image words all 0xFFFFFFFF: OK. A blank key row is not a lock.
 * - Not opted in, non-blank image words: CLAMP.
 * - Opted in, image words equal `allowed`: OK.
 * - Opted in, image words differ: REFUSE. */
enum f05_key_verdict f05_keys_check(const uint32_t *allowed,
				    const uint32_t image_keys[F05_KEY_WORDS]);

#endif
