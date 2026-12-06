/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <string.h>
#include "tms470r1f05_layout.h"

#define S(base, len, bank, idx) { (base), (len), (bank), (idx) }

/* SPNS004I Table 3, "Flash Sector Addresses". The OTP sector overlays
 * sector 0 and is not listed. */
static const struct f05_sector vf67a_sectors[] = {
	S(0x00000, 0x04000, 0, 0),
	S(0x04000, 0x04000, 0, 1),
	S(0x08000, 0x08000, 0, 2),
	S(0x10000, 0x08000, 0, 3),
	S(0x18000, 0x08000, 0, 4),
	S(0x20000, 0x08000, 0, 5),
	S(0x28000, 0x08000, 0, 6),
	S(0x30000, 0x08000, 0, 7),
	S(0x38000, 0x04000, 0, 8),
	S(0x3C000, 0x04000, 0, 9),
	S(0x40000, 0x10000, 1, 0),
	S(0x50000, 0x10000, 1, 1),
	S(0x60000, 0x10000, 1, 2),
	S(0x70000, 0x10000, 1, 3),
};

/* SPNS108B Table 4, "B768 Flash Memory Banks and Sectors" (p14). Bank 0
 * matches the VF67A; banks 1 and 2 are four 64K sectors each. */
static const struct f05_sector b768_sectors[] = {
	S(0x00000, 0x04000, 0, 0),
	S(0x04000, 0x04000, 0, 1),
	S(0x08000, 0x08000, 0, 2),
	S(0x10000, 0x08000, 0, 3),
	S(0x18000, 0x08000, 0, 4),
	S(0x20000, 0x08000, 0, 5),
	S(0x28000, 0x08000, 0, 6),
	S(0x30000, 0x08000, 0, 7),
	S(0x38000, 0x04000, 0, 8),
	S(0x3C000, 0x04000, 0, 9),
	S(0x40000, 0x10000, 1, 0),
	S(0x50000, 0x10000, 1, 1),
	S(0x60000, 0x10000, 1, 2),
	S(0x70000, 0x10000, 1, 3),
	S(0x80000, 0x10000, 2, 0),
	S(0x90000, 0x10000, 2, 1),
	S(0xA0000, 0x10000, 2, 2),
	S(0xB0000, 0x10000, 2, 3),
};

#define N(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))

const struct f05_part f05_parts[] = {
	{
		.name      = "tms470r1vf67a",
		.fm_base   = 0xFFE88000u,
		.sram_base = 0x00200000u,
		.sram_len  = 0x8000u,
		.sectors   = vf67a_sectors,
		.n_sectors = N(vf67a_sectors),
		/* The text says "last four words of the first 8K sector"
		 * (0x1FF0), but Table 3 makes sector 0 16K. Bench B1-06: a
		 * match at 0x3FF0 sets PROTL2DIS and one at 0x1FF0 does not,
		 * and 0x1FF0 holds ordinary data. One guard. */
		.guard     = { { 0x3FF0u, F05_FMPKEY_ROW_BYTES } },
		/* SPNA091A §1 describes its example device (512K in two
		 * banks, 48 MHz) with keys at 0x3FF0; bench B1-06 confirms
		 * it for this part. */
		.key_row   = 0x3FF0u,
		.mpu_base  = 0xFFE84000u,
		/* bench B1-10: GCR_N 0x60/61/62/63 measured 60/30/15/7.5
		 * MHz, so bits 1:0 select SYSCLK / {1,2,4,8} (the R set of
		 * SPNS004I's f(SYS) footnote). */
		.gcr_n_div = true,
		/* bench B5: both dies of the production unit reprogrammed
		 * from backup and margin-clean; B1-B3 on a single-die board. */
		.validated = true,
		.source    = "SPNS004I Table 3 (sectors); memory map table "
			     "(flash control 0xFFE8_8000); \"RAM\" (32K, "
			     "relocatable by memory select); \"flash "
			     "protection keys\" (key row); memory map table "
			     "(MPU control 0xFFE8_4000)",
	},
	{
		.name      = "tms470r1b768",
		.fm_base   = 0xFFE88000u,
		.sram_base = 0x00200000u,
		.sram_len  = 0xC000u,
		.sectors   = b768_sectors,
		.n_sectors = N(b768_sectors),
		/* "last 4 words of the first 16K sector": sector 0 is 16K,
		 * so this is unambiguous. No MSM on this part. */
		.guard     = { { 0x3FF0u, F05_FMPKEY_ROW_BYTES }, { 0, 0 } },
		.key_row   = 0x3FF0u,
		.mpu_base  = 0xFFE84000u,
		.validated = false,
		.source    = "SPNS108B Table 4 p14 (sectors); Table 5 p15 "
			     "(flash control 0xFFE8_8000); RAM p13 (48K, "
			     "memory selects 2 and 3); flash protection keys "
			     "p13; MPU 0xFFE8_4000 (memory map)",
	},
};

const unsigned f05_n_parts = N(f05_parts);

const struct f05_part *f05_part_default(void)
{
	return &f05_parts[0];
}

const struct f05_part *f05_part_by_name(const char *name)
{
	if (!name)
		return NULL;
	for (unsigned i = 0; i < f05_n_parts; i++)
		if (strcmp(f05_parts[i].name, name) == 0)
			return &f05_parts[i];
	return NULL;
}

uint32_t f05_flash_size(const struct f05_part *p)
{
	const struct f05_sector *last = &p->sectors[p->n_sectors - 1];
	return last->base + last->len;
}

int f05_num_banks(const struct f05_part *p)
{
	return p->sectors[p->n_sectors - 1].bank + 1;
}

int f05_bank_range(const struct f05_part *p, int bank,
		   uint32_t *base, uint32_t *len)
{
	int first = -1, last = -1;
	for (unsigned i = 0; i < p->n_sectors; i++) {
		if (p->sectors[i].bank != bank)
			continue;
		if (first < 0)
			first = (int)i;
		last = (int)i;
	}
	if (first < 0)
		return -1;
	if (base)
		*base = p->sectors[first].base;
	if (len)
		*len = p->sectors[last].base + p->sectors[last].len -
		       p->sectors[first].base;
	return 0;
}

int f05_bank_first_sector(const struct f05_part *p, uint32_t bank_base)
{
	for (unsigned i = 0; i < p->n_sectors; i++) {
		if (p->sectors[i].base == bank_base &&
		    p->sectors[i].idx_in_bank == 0)
			return (int)i;
	}
	return -1;
}

int f05_bank_num_sectors(const struct f05_part *p, uint32_t bank_base)
{
	int first = f05_bank_first_sector(p, bank_base);
	if (first < 0)
		return -1;
	int n = 0;
	uint8_t bank = p->sectors[first].bank;
	for (unsigned i = (unsigned)first;
	     i < p->n_sectors && p->sectors[i].bank == bank; i++)
		n++;
	return n;
}

int f05_sector_of_offset(const struct f05_part *p, uint32_t addr)
{
	for (unsigned i = 0; i < p->n_sectors; i++) {
		const struct f05_sector *s = &p->sectors[i];
		if (addr >= s->base && addr - s->base < s->len)
			return (int)i;
	}
	return -1;
}

uint32_t f05_sector_size(const struct f05_part *p, int idx)
{
	if (idx < 0 || (unsigned)idx >= p->n_sectors)
		return 0;
	return p->sectors[idx].len;
}

uint32_t f05_sector_mask(const struct f05_part *p, int first, int last)
{
	if (first < 0 || first > last || (unsigned)last >= p->n_sectors ||
	    last > 31)
		return 0;
	uint32_t mask = 0;
	for (int i = first; i <= last; i++)
		mask |= (uint32_t)1 << i;
	return mask;
}

int f05_desc_for_sector(const struct f05_part *p, int idx,
			struct f05_sector_desc *d)
{
	if (!d || idx < 0 || (unsigned)idx >= p->n_sectors)
		return -1;
	const struct f05_sector *s = &p->sectors[idx];
	d->addr = s->base;
	d->len  = s->len;
	d->bank = s->bank;
	/* SPNU213B §4.8: BSE[15:0] in FMBSEA, BSE[31:16] in FMBSEB; the
	 * mailbox packs them as FMBSEA | (FMBSEB << 16). */
	d->bse  = (uint32_t)1 << s->idx_in_bank;
	return 0;
}

int f05_plan_write(const struct f05_part *p, uint32_t offset, uint32_t count,
		   struct f05_write_plan *plan)
{
	if (!p || !plan || count == 0)
		return -1;
	uint32_t size = f05_flash_size(p);
	if (offset >= size)
		return -1;
	/* Guard the addition against wraparound before range-checking. */
	if (count > size - offset)
		return -1;

	uint32_t start = offset & ~3u;
	uint32_t end   = (offset + count + 3u) & ~3u;

	plan->head_pad = offset - start;
	plan->tail_pad = end - (offset + count);
	plan->nchunks  = 0;

	uint32_t pos = start;
	while (pos < end) {
		uint32_t remain = end - pos;

		/* Never cross a bank boundary in a single OP_PROGRAM. */
		int si = f05_sector_of_offset(p, pos);
		uint32_t bbase, blen;
		if (si < 0 || f05_bank_range(p, p->sectors[si].bank,
					     &bbase, &blen) != 0)
			return -1;
		uint32_t bank_end = bbase + blen;
		if (bank_end - pos < remain)
			remain = bank_end - pos;

		if (remain > F05_WRITE_CHUNK)
			remain = F05_WRITE_CHUNK;

		if (plan->nchunks >= F05_MAX_CHUNKS)
			return -1;

		plan->chunks[plan->nchunks].flash_offset = pos;
		plan->chunks[plan->nchunks].buf_addr     = F05_BUF_ADDR;
		plan->chunks[plan->nchunks].len          = remain;
		plan->nchunks++;
		pos += remain;
	}

	return 0;
}
