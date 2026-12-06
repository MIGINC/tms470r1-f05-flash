/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Invariants every part-table entry must satisfy. */
#include <stdint.h>
#include <string.h>
#include "minunit.h"
#include "tms470r1f05_layout.h"

static void check_part(const struct f05_part *p)
{
	printf("-- %s\n", p->name);
	MU_ASSERT("has a name", p->name && p->name[0]);
	MU_ASSERT("has a source citation", p->source && p->source[0]);
	MU_ASSERT("fm_base is non-zero", p->fm_base != 0);
	MU_ASSERT("has sectors", p->n_sectors > 0);
	MU_ASSERT("sector count fits caller arrays",
		  p->n_sectors <= F05_MAX_SECTORS);
	MU_ASSERT("flash fits the planner bound",
		  f05_flash_size(p) <= F05_MAX_FLASH);
	MU_ASSERT("SRAM covers the ABI window",
		  p->sram_base <= F05_SRAM_LO &&
		  p->sram_base + p->sram_len >= F05_SRAM_HI);

	/* Sectors tile the flash from 0 with no gap or overlap; banks run
	 * 0,1,2.. in address order; idx_in_bank restarts at 0 per bank and
	 * counts up by one. */
	uint32_t expect = 0;
	int bank = 0, idx = 0;
	for (unsigned i = 0; i < p->n_sectors; i++) {
		const struct f05_sector *s = &p->sectors[i];
		MU_ASSERT_U32("sectors are contiguous", expect, s->base);
		MU_ASSERT("sector length is a non-zero word multiple",
			  s->len && (s->len % 4) == 0);
		MU_ASSERT("sector length is a chunk multiple",
			  (s->len % F05_WRITE_CHUNK) == 0 ||
			  (F05_WRITE_CHUNK % s->len) == 0);
		if (i > 0 && s->bank != bank) {
			MU_ASSERT_INT("banks are consecutive", bank + 1, s->bank);
			bank = s->bank;
			idx = 0;
		}
		MU_ASSERT_INT("first bank is 0", bank, s->bank);
		MU_ASSERT_INT("idx_in_bank counts up", idx, s->idx_in_bank);
		MU_ASSERT("idx_in_bank fits BSE[31:0]",
			  s->idx_in_bank < F05_MAX_SECTORS_PER_BANK);
		idx++;
		expect += s->len;
	}
	MU_ASSERT("bank count within FMMAC2.BANK",
		  f05_num_banks(p) <= F05_MAX_BANKS);
	MU_ASSERT_U32("flash size is the end of the last sector",
		      expect, f05_flash_size(p));

	/* Guards: word-aligned and inside a single sector. */
	int nguard = 0;
	for (int g = 0; g < F05_MAX_GUARDS; g++) {
		uint32_t b = p->guard[g][0], l = p->guard[g][1];
		if (!l)
			continue;
		nguard++;
		MU_ASSERT("guard is word-aligned", (b % 4) == 0 && (l % 4) == 0);
		int s0 = f05_sector_of_offset(p, b);
		int s1 = f05_sector_of_offset(p, b + l - 1);
		MU_ASSERT("guard lies in flash", s0 >= 0);
		MU_ASSERT_INT("guard lies in one sector", s0, s1);
	}
	MU_ASSERT("at least one guard row", nguard > 0);

	/* The key row is a guarded, 16-byte row in bank 0 (the stub selects
	 * bank 0 for the key match). */
	int kg = 0;
	for (int g = 0; g < F05_MAX_GUARDS; g++)
		if (p->guard[g][1] && p->key_row >= p->guard[g][0] &&
		    p->key_row + F05_FMPKEY_ROW_BYTES <= p->guard[g][0] + p->guard[g][1])
			kg = 1;
	MU_ASSERT("key row is inside a guard row", kg);
	int ks = f05_sector_of_offset(p, p->key_row);
	MU_ASSERT("key row is in bank 0", ks >= 0 && p->sectors[ks].bank == 0);
	MU_ASSERT("mpu_base is set", p->mpu_base != 0);

	/* SPNU213B §5.3: the flash decodes eight times its largest bank and
	 * nothing else may be mapped there, so the stub's SRAM window must
	 * lie above that space. */
	uint32_t largest = 0;
	for (int b = 0; b < f05_num_banks(p); b++) {
		uint32_t bb, bl;
		if (f05_bank_range(p, b, &bb, &bl) == 0 && bl > largest)
			largest = bl;
	}
	MU_ASSERT("SRAM window is above the flash decode space",
		  8u * largest <= F05_SRAM_LO);

	MU_ASSERT("name round-trips", f05_part_by_name(p->name) == p);
}

MU_MAIN(
	int nvalid = 0;
	const struct f05_part *valid = NULL;

	for (unsigned i = 0; i < f05_n_parts; i++) {
		check_part(&f05_parts[i]);
		if (f05_parts[i].validated) {
			nvalid++;
			valid = &f05_parts[i];
		}
		for (unsigned j = 0; j < i; j++)
			MU_ASSERT("names are unique",
				  strcmp(f05_parts[i].name, f05_parts[j].name));
	}
	MU_ASSERT_INT("exactly one part is validated", 1, nvalid);
	MU_ASSERT("the validated part is the VF67A",
		  valid && strcmp(valid->name, "tms470r1vf67a") == 0);
	MU_ASSERT("the default is the VF67A",
		  strcmp(f05_part_default()->name, "tms470r1vf67a") == 0);
	MU_ASSERT("unknown name gives NULL", f05_part_by_name("tms470r1xyz") == NULL);
	MU_ASSERT("NULL name gives NULL", f05_part_by_name(NULL) == NULL);
)
