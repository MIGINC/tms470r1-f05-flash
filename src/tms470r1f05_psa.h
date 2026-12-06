/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Host-side computation of the Parallel Signature Analysis (PSA) signature.
 *
 * The algorithm is published: SPNU501H (F021 Flash API Reference Guide),
 * Appendix D, gives the primitive polynomial
 * f(X) = 1 + X + X^2 + X^22 + X^31, the 0x00400007 mask, and reference C.
 * On the TMS470R1 the same signature is produced by the CPUPSA hardware
 * as the CPU reads flash (SPNU189H §8, §9.22). This function reproduces
 * it on the host, so an image can be checked without the chip.
 *
 * Words are fed big-endian because the target is big-endian.
 * tests/test_psa.c checks this against the App. D reference; its pattern
 * signatures are confirmed on silicon (bench B3-09, docs/bench.md).
 *
 * No OpenOCD dependency — unit-tested with a host compiler.
 */
#ifndef TMS470R1F05_PSA_H
#define TMS470R1F05_PSA_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "tms470r1f05_layout.h"

/* PSA over `len` bytes. Trailing bytes that do not complete a 32-bit
 * word are ignored, as on the chip. */
uint32_t f05_psa(const uint8_t *data, size_t len, uint32_t seed);

/* True if the 4-byte word at `addr` lies in one of the part's guard
 * rows. Guard rows are excluded from per-sector PSA on both the chip and
 * the host, since reads of a key row through the flash module need not
 * match a JTAG dump. */
bool f05_psa_word_guarded(const struct f05_part *p, uint32_t addr);

/* Per-sector signatures over a full-flash image, laid out to compare
 * directly with the chip's PSA_BATCH result: sigs[i] is global sector i.
 *
 * `img_len` may be shorter than the flash; the missing tail is treated
 * as 0xFF, which is what an erased sector reads as. Words inside a guard
 * row are skipped (the seed carries across the gap).
 *
 * Returns 0 on success, -1 if an argument is NULL or img_len exceeds the
 * flash. `sigs` must hold p->n_sectors entries. */
int f05_psa_image_map(const struct f05_part *p, const uint8_t *img,
		      size_t img_len, uint32_t seed, uint32_t *sigs);

#endif
