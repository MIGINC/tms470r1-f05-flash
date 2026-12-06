/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "tms470r1f05_keys.h"

bool f05_keys_overlap(const struct f05_part *p, uint32_t addr, uint32_t len)
{
	if (!p || len == 0)
		return false;
	for (int g = 0; g < F05_MAX_GUARDS; g++) {
		uint32_t b = p->guard[g][0], l = p->guard[g][1];
		if (!l)
			continue;
		/* Overlap of [addr, addr+len) and [b, b+l), without
		 * computing either end (no wraparound). */
		if (addr < b ? (b - addr < len) : (addr - b < l))
			return true;
	}
	return false;
}

int f05_keys_from_image(const struct f05_part *p, int guard_idx,
			const uint8_t *image, uint32_t image_base,
			size_t image_len, uint32_t out[F05_KEY_WORDS])
{
	if (!p || !out || guard_idx < 0 || guard_idx >= F05_MAX_GUARDS ||
	    p->guard[guard_idx][1] == 0)
		return -1;
	uint32_t row = p->guard[guard_idx][0];
	for (int w = 0; w < F05_KEY_WORDS; w++) {
		uint32_t v = 0;
		for (int j = 0; j < 4; j++) {
			uint32_t a = row + (uint32_t)(w * 4 + j);
			uint8_t byte = 0xFF;
			if (image && a >= image_base && a - image_base < image_len)
				byte = image[a - image_base];
			v = (v << 8) | byte;
		}
		out[w] = v;
	}
	return 0;
}

enum f05_key_verdict f05_keys_check(const uint32_t *allowed,
				    const uint32_t image_keys[F05_KEY_WORDS])
{
	bool blank = true;
	for (int i = 0; i < F05_KEY_WORDS; i++)
		if (image_keys[i] != 0xFFFFFFFFu)
			blank = false;
	if (blank)
		return F05_KEYS_OK;
	if (!allowed)
		return F05_KEYS_CLAMP;
	for (int i = 0; i < F05_KEY_WORDS; i++)
		if (allowed[i] != image_keys[i])
			return F05_KEYS_REFUSE;
	return F05_KEYS_OK;
}
