/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "tms470r1f05_psa.h"

#define F05_PSA_POLY  0x00400007u  /* SPNU501H App. D */

uint32_t f05_psa(const uint8_t *data, size_t len, uint32_t seed)
{
	uint32_t s = seed;
	size_t nwords = len / 4;

	for (size_t i = 0; i < nwords; i++) {
		uint32_t w = ((uint32_t)data[i * 4 + 0] << 24) |
			     ((uint32_t)data[i * 4 + 1] << 16) |
			     ((uint32_t)data[i * 4 + 2] << 8)  |
			      (uint32_t)data[i * 4 + 3];
		uint32_t msb = s & 0x80000000u;
		s <<= 1;
		s ^= w;
		if (msb)
			s ^= F05_PSA_POLY;
	}
	return s;
}

bool f05_psa_word_guarded(const struct f05_part *p, uint32_t addr)
{
	for (int g = 0; g < F05_MAX_GUARDS; g++) {
		uint32_t base = p->guard[g][0], len = p->guard[g][1];
		if (len && addr >= base && addr - base < len)
			return true;
	}
	return false;
}

int f05_psa_image_map(const struct f05_part *p, const uint8_t *img,
		      size_t img_len, uint32_t seed, uint32_t *sigs)
{
	if (!p || !img || !sigs || img_len > f05_flash_size(p))
		return -1;

	for (unsigned i = 0; i < p->n_sectors; i++) {
		const struct f05_sector *sec = &p->sectors[i];
		uint32_t s = seed;
		for (uint32_t k = 0; k < sec->len; k += 4) {
			uint32_t a = sec->base + k;
			if (f05_psa_word_guarded(p, a))
				continue;
			uint8_t b[4];
			for (int j = 0; j < 4; j++)
				b[j] = (a + (uint32_t)j < img_len)
					? img[a + j] : 0xFF;
			s = f05_psa(b, 4, s);
		}
		sigs[i] = s;
	}
	return 0;
}
