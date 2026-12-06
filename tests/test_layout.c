/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include "minunit.h"
#include "tms470r1f05_layout.h"

MU_MAIN(
	const struct f05_part *P = f05_part_by_name("tms470r1vf67a");
	MU_ASSERT("VF67A is in the table", P != NULL);
	if (!P)
		return 1;

	/* The table must tile the whole device with no gaps or overlaps. */
	uint32_t expect_off = 0;
	for (unsigned i = 0; i < P->n_sectors; i++) {
		MU_ASSERT_U32("sector offsets are contiguous",
			      expect_off, P->sectors[i].base);
		expect_off += P->sectors[i].len;
	}
	MU_ASSERT_U32("sectors sum to the flash size", f05_flash_size(P), expect_off);

	/* Spot-check the documented geometry. */
	MU_ASSERT_U32("sector 0 at 0x0",      0x00000, P->sectors[0].base);
	MU_ASSERT_U32("sector 0 is 16K",      0x04000, P->sectors[0].len);
	MU_ASSERT_U32("sector 2 at 0x8000",   0x08000, P->sectors[2].base);
	MU_ASSERT_U32("sector 2 is 32K",      0x08000, P->sectors[2].len);
	MU_ASSERT_U32("sector 9 at 0x3C000",  0x3C000, P->sectors[9].base);
	MU_ASSERT_U32("sector 9 is 16K",      0x04000, P->sectors[9].len);
	MU_ASSERT_U32("sector 10 at 0x40000", 0x40000, P->sectors[10].base);
	MU_ASSERT_U32("sector 13 is 64K",     0x10000, P->sectors[13].len);

	/* Bank mapping: bank 0 owns 0..9, bank 1 owns 10..13. */
	MU_ASSERT_INT("bank0 first sector",  0, f05_bank_first_sector(P, 0x00000));
	MU_ASSERT_INT("bank0 sector count", 10, f05_bank_num_sectors(P, 0x00000));
	MU_ASSERT_INT("bank1 first sector", 10, f05_bank_first_sector(P, 0x40000));
	MU_ASSERT_INT("bank1 sector count",  4, f05_bank_num_sectors(P, 0x40000));
	MU_ASSERT_INT("unknown bank base rejected", -1, f05_bank_first_sector(P, 0x12345));

	/* Offset -> global sector index, including both bank edges. */
	MU_ASSERT_INT("offset 0",        0,  f05_sector_of_offset(P, 0x00000));
	MU_ASSERT_INT("last of bank0",   9,  f05_sector_of_offset(P, 0x3FFFF));
	MU_ASSERT_INT("first of bank1", 10,  f05_sector_of_offset(P, 0x40000));
	MU_ASSERT_INT("last of device", 13,  f05_sector_of_offset(P, 0x7FFFF));
	MU_ASSERT_INT("past the end",   -1,  f05_sector_of_offset(P, 0x80000));

	/* Erase bitmask for OP_ERASE_BATCH. */
	MU_ASSERT_U32("mask 0..0",   0x0001, f05_sector_mask(P, 0, 0));
	MU_ASSERT_U32("mask 10..13", 0x3C00, f05_sector_mask(P, 10, 13));
	MU_ASSERT_U32("mask 0..13",  0x3FFF, f05_sector_mask(P, 0, 13));
	MU_ASSERT_U32("inverted range is empty", 0, f05_sector_mask(P, 5, 2));

	MU_ASSERT_U32("FMPKEY row size", 16, F05_FMPKEY_ROW_BYTES);
	MU_ASSERT_U32("flash control base", 0xFFE88000u, P->fm_base);
	MU_ASSERT_INT("two banks", 2, f05_num_banks(P));
	uint32_t bb, bl;
	MU_ASSERT_INT("bank 1 range", 0, f05_bank_range(P, 1, &bb, &bl));
	MU_ASSERT_U32("bank 1 base", 0x40000, bb);
	MU_ASSERT_U32("bank 1 len", 0x40000, bl);
	MU_ASSERT_INT("no bank 2", -1, f05_bank_range(P, 2, &bb, &bl));
	MU_ASSERT_U32("mask above bit 31 is empty", 0, f05_sector_mask(P, 0, 32));

	/* One key row, bench B1-06. */
	MU_ASSERT_U32("guard 0 base", 0x3FF0, P->guard[0][0]);
	MU_ASSERT_U32("guard 1 unused", 0, P->guard[1][1]);

	/* Descriptors: bank and the BSE bit, SPNU213B §4.8. */
	struct f05_sector_desc d;
	MU_ASSERT_INT("desc 0", 0, f05_desc_for_sector(P, 0, &d));
	MU_ASSERT_U32("s0 addr", 0x00000, d.addr);
	MU_ASSERT_U32("s0 len",  0x04000, d.len);
	MU_ASSERT_U32("s0 bank", 0, d.bank);
	MU_ASSERT_U32("s0 bse",  0x0001, d.bse);
	MU_ASSERT_INT("desc 9", 0, f05_desc_for_sector(P, 9, &d));
	MU_ASSERT_U32("s9 addr", 0x3C000, d.addr);
	MU_ASSERT_U32("s9 bank", 0, d.bank);
	MU_ASSERT_U32("s9 bse",  0x0200, d.bse);
	MU_ASSERT_INT("desc 10", 0, f05_desc_for_sector(P, 10, &d));
	MU_ASSERT_U32("s10 addr", 0x40000, d.addr);
	MU_ASSERT_U32("s10 len",  0x10000, d.len);
	MU_ASSERT_U32("s10 bank", 1, d.bank);
	MU_ASSERT_U32("s10 bse",  0x0001, d.bse);
	MU_ASSERT_INT("desc 13", 0, f05_desc_for_sector(P, 13, &d));
	MU_ASSERT_U32("s13 addr", 0x70000, d.addr);
	MU_ASSERT_U32("s13 bank", 1, d.bank);
	MU_ASSERT_U32("s13 bse",  0x0008, d.bse);
	MU_ASSERT_INT("desc 14 out of range", -1, f05_desc_for_sector(P, 14, &d));
	MU_ASSERT_INT("desc -1 out of range", -1, f05_desc_for_sector(P, -1, &d));
)
