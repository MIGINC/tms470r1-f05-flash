/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "f05_logic.h"

int f05_desc_ok(const struct f05_desc *d, uint32_t fm_n_banks)
{
	if ((d->addr & 3u) || (d->len & 3u) || d->len == 0u)
		return 0;
	if (d->bank >= 8u || d->bank >= fm_n_banks)
		return 0;
	if (d->bse == 0u)
		return 0;
	if (d->len - 1u > 0xFFFFFFFFu - d->addr)
		return 0;
	return 1;
}

int f05_guarded(const uint32_t guard[2][2], uint32_t addr)
{
	int g;

	for (g = 0; g < 2; g++) {
		if (guard[g][1] != 0u && addr >= guard[g][0] &&
		    addr - guard[g][0] < guard[g][1])
			return 1;
	}
	return 0;
}

uint32_t f05_clamp(const uint32_t guard[2][2], uint32_t addr,
		   uint32_t *words, uint32_t n, int allow)
{
	uint32_t i, count = 0u;

	for (i = 0u; i < n; i++) {
		/* Count only the words the clamp changes: a blank word is
		 * already what the clamp would write (bench B3-01). */
		if (allow || words[i] == 0xFFFFFFFFu ||
		    !f05_guarded(guard, addr + 4u * i))
			continue;
		count++;
		words[i] = 0xFFFFFFFFu;
	}
	return count;
}

/* SPNU501H App. D: primitive polynomial f(X) = 1 + X + X^2 + X^22 + X^31.
 * Each step shifts the signature left by one and XORs in the data word;
 * if the bit shifted out (X^31) was set, the feedback taps (X^22, X^1,
 * X^0, i.e. 0x00400007) are XORed in as well. */
#define F05_PSA_TAPS 0x00400007u

uint32_t f05_psa_step(uint32_t sig, uint32_t word)
{
	uint32_t next = (sig << 1) ^ word;

	if (sig & 0x80000000u)
		next ^= F05_PSA_TAPS;
	return next;
}

uint32_t f05_psa_range(uint32_t seed, f05_read_fn rd, uint32_t addr,
		       uint32_t len, const uint32_t guard[2][2])
{
	uint32_t off, sig = seed;

	for (off = 0u; off + 4u <= len; off += 4u) {
		if (guard && f05_guarded(guard, addr + off))
			continue;
		sig = f05_psa_step(sig, rd(addr + off));
	}
	return sig;
}
