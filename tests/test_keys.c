/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>
#include "minunit.h"
#include "tms470r1f05_keys.h"

MU_MAIN(
	const struct f05_part *P = f05_part_by_name("tms470r1vf67a");
	MU_ASSERT("VF67A present", P != NULL);
	if (!P)
		return 1;

	/* Overlap: the VF67A guard is [0x3FF0,0x4000) (bench B1-06). */
	MU_ASSERT("whole sector 0 overlaps", f05_keys_overlap(P, 0, 0x4000));
	MU_ASSERT("exact row overlaps", f05_keys_overlap(P, 0x3FF0, 16));
	MU_ASSERT("last byte of row overlaps", f05_keys_overlap(P, 0x3FFF, 1));
	MU_ASSERT("ending just before row is clear", !f05_keys_overlap(P, 0x3F00, 0xF0));
	MU_ASSERT("ending on first byte overlaps", f05_keys_overlap(P, 0x3F00, 0xF1));
	MU_ASSERT("starting after row is clear", !f05_keys_overlap(P, 0x4000, 0x100));
	MU_ASSERT("0x1FF0 is ordinary data", !f05_keys_overlap(P, 0x1FFC, 4));
	MU_ASSERT("below the row is clear", !f05_keys_overlap(P, 0x0, 0x3FF0));
	MU_ASSERT("bank 1 is clear", !f05_keys_overlap(P, 0x40000, 0x40000));
	MU_ASSERT("zero length is clear", !f05_keys_overlap(P, 0x3FF0, 0));
	MU_ASSERT("huge range from 0 overlaps", f05_keys_overlap(P, 0, 0xFFFFFFFFu));
	MU_ASSERT("range near top does not wrap", !f05_keys_overlap(P, 0xFFFFFF00u, 0x100));

	/* Extraction, big-endian, from an image based at 0x3000. */
	uint8_t img[0x1000];
	memset(img, 0xFF, sizeof(img));
	const uint8_t k[16] = { 0x01, 0x02, 0x03, 0x04, 0x11, 0x12, 0x13, 0x14,
				0x21, 0x22, 0x23, 0x24, 0x31, 0x32, 0x33, 0x34 };
	memcpy(img + 0xFF0, k, 16);
	uint32_t out[4];
	MU_ASSERT_INT("extract guard 0", 0,
		      f05_keys_from_image(P, 0, img, 0x3000, sizeof(img), out));
	MU_ASSERT_U32("key 0", 0x01020304u, out[0]);
	MU_ASSERT_U32("key 3", 0x31323334u, out[3]);
	MU_ASSERT_INT("extract guard 0 (outside image)", 0,
		      f05_keys_from_image(P, 0, img, 0x5000, sizeof(img), out));
	MU_ASSERT_U32("outside the image reads blank", 0xFFFFFFFFu, out[0]);
	/* An image ending mid-row: the missing words read blank. */
	MU_ASSERT_INT("partial row", 0,
		      f05_keys_from_image(P, 0, img, 0x3000, 0xFF8, out));
	MU_ASSERT_U32("partial row word 1", 0x11121314u, out[1]);
	MU_ASSERT_U32("partial row word 2 blank", 0xFFFFFFFFu, out[2]);
	MU_ASSERT_INT("unused guard index", -1,
		      f05_keys_from_image(P, 1, img, 0x3000, sizeof(img), out));
	MU_ASSERT_INT("bad guard index", -1,
		      f05_keys_from_image(P, 2, img, 0x3000, sizeof(img), out));
	MU_ASSERT_INT("negative guard index", -1,
		      f05_keys_from_image(P, -1, img, 0x3000, sizeof(img), out));

	/* Policy. */
	const uint32_t blank[4] = { ~0u, ~0u, ~0u, ~0u };
	const uint32_t keys[4]  = { 0x01020304u, 0x11121314u, 0x21222324u, 0x31323334u };
	uint32_t other[4];
	memcpy(other, keys, sizeof(other));
	other[3] ^= 1;
	const uint32_t one_set[4] = { ~0u, ~0u, ~0u, 0x7FFFFFFFu };

	MU_ASSERT_INT("blank image, no opt-in: OK", F05_KEYS_OK, f05_keys_check(NULL, blank));
	MU_ASSERT_INT("blank image, opted in: OK", F05_KEYS_OK, f05_keys_check(keys, blank));
	MU_ASSERT_INT("keys, no opt-in: CLAMP", F05_KEYS_CLAMP, f05_keys_check(NULL, keys));
	MU_ASSERT_INT("one non-blank word: CLAMP", F05_KEYS_CLAMP, f05_keys_check(NULL, one_set));
	MU_ASSERT_INT("keys, matching opt-in: OK", F05_KEYS_OK, f05_keys_check(keys, keys));
	MU_ASSERT_INT("keys, one bit off: REFUSE", F05_KEYS_REFUSE, f05_keys_check(other, keys));
	MU_ASSERT_INT("opted in with blank, image has keys: REFUSE",
		      F05_KEYS_REFUSE, f05_keys_check(blank, keys));
)
