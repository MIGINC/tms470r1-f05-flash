/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TMS470R1 F05 flash geometry: a per-part table, lookups, write planning
 * and the per-sector descriptors passed to the stub.
 *
 * Deliberately free of any OpenOCD dependency so it can be unit-tested
 * with a host compiler. See docs/parts.md.
 */
#ifndef TMS470R1F05_LAYOUT_H
#define TMS470R1F05_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

/* SPNU213B §3.4.1: at most 32 sectors per bank.
 * SPNU213B §4.12 (FMMAC2.BANK[2:0]): at most eight banks. */
#define F05_MAX_SECTORS_PER_BANK  32
#define F05_MAX_BANKS             8
/* Upper bound on sectors in any table entry, for caller-side arrays. */
#define F05_MAX_SECTORS           64

#define F05_FMPKEY_ROW_BYTES      16u   /* four 32-bit keys, SPNU213B §3.4.2 */
#define F05_MAX_GUARDS            2

/* SRAM map shared with the stub: stub/f05_abi.h is the contract.
 *
 * The stub's load address and entry point are NOT here: they are emitted
 * as F05_STUB_LOAD / F05_STUB_ENTRY by tms470r1f05_stub.inc, which is
 * generated from the ELF and is the single source of truth for them. */
#include "f05_abi.h"
#define F05_CMD_BASE           F05_MAILBOX
#define F05_BUF_ADDR           F05_STAGING
#define F05_BUF_SIZE           F05_STAGING_SIZE
#define F05_SRAM_LO            0x00200000u
#define F05_SRAM_HI            0x00208000u
/* The ABI needs this much SRAM mapped at F05_SRAM_LO. */
#define F05_SRAM_REQUIRED      (F05_SRAM_HI - F05_SRAM_LO)

/* Largest single OP_PROGRAM payload. 16 KB leaves headroom inside
 * F05_BUF_SIZE and divides every sector size in the table evenly. */
#define F05_WRITE_CHUNK        0x4000u

struct f05_sector {
	uint32_t base;          /* device address */
	uint32_t len;           /* bytes */
	uint8_t  bank;          /* FMMAC2.BANK value */
	uint8_t  idx_in_bank;   /* bit number in BSE[31:0] */
};

struct f05_part {
	const char *name;               /* "tms470r1vf67a" */
	uint32_t fm_base;               /* flash control registers */
	uint32_t sram_base, sram_len;   /* for the ABI check */
	const struct f05_sector *sectors;
	unsigned n_sectors;             /* global order, ascending address */
	uint32_t guard[F05_MAX_GUARDS][2]; /* {base,len}; len 0 = unused */
	uint32_t key_row;               /* the FMPKEY row the stub matches */
	uint32_t mpu_base;              /* MPU control registers */
	bool gcr_n_div;                 /* GCR_N[1:0] = log2(SYSCLK divider),
					   bench B1-10; driver slows SYSCLK */
	bool validated;
	const char *source;             /* citations for every field */
};

extern const struct f05_part f05_parts[];
extern const unsigned f05_n_parts;

/* The part used when the `flash bank` line names none. */
const struct f05_part *f05_part_default(void);

/* Exact, case-sensitive match on `name`, or NULL. */
const struct f05_part *f05_part_by_name(const char *name);

/* Total flash bytes (end of the last sector). */
uint32_t f05_flash_size(const struct f05_part *p);

/* Number of distinct banks. Banks are numbered 0..n-1 in address order. */
int f05_num_banks(const struct f05_part *p);

/* Base address and size of bank `bank`, or -1 if there is no such bank. */
int f05_bank_range(const struct f05_part *p, int bank,
		   uint32_t *base, uint32_t *len);

/* Global index of the first sector of the bank whose base is
 * `bank_base`, or -1 if `bank_base` is not a bank base. */
int f05_bank_first_sector(const struct f05_part *p, uint32_t bank_base);

/* Number of sectors in that bank, or -1. */
int f05_bank_num_sectors(const struct f05_part *p, uint32_t bank_base);

/* Global sector index containing `addr`, or -1 if out of range. */
int f05_sector_of_offset(const struct f05_part *p, uint32_t addr);

/* Size in bytes of global sector `idx`, or 0 if out of range. */
uint32_t f05_sector_size(const struct f05_part *p, int idx);

/* Bit i set for each global sector in [first, last]. Returns 0 if the
 * range is inverted or out of range, or if `last` is above bit 31. */
uint32_t f05_sector_mask(const struct f05_part *p, int first, int last);

/* Same shape as struct f05_desc in stub/f05_abi.h. */
struct f05_sector_desc {
	uint32_t addr;          /* sector base */
	uint32_t len;           /* sector bytes */
	uint32_t bank;          /* FMMAC2.BANK value, SPNU213B §4.12 */
	uint32_t bse;           /* FMBSEA | (FMBSEB << 16), SPNU213B §4.8 */
};

/* Fill `d` for global sector `idx`. Returns 0, or -1 if out of range. */
int f05_desc_for_sector(const struct f05_part *p, int idx,
			struct f05_sector_desc *d);

/* A whole-device write is flash_size / F05_WRITE_CHUNK chunks, plus one
 * spare per bank for unaligned starts. Sized for the largest part. */
#define F05_MAX_FLASH          0x100000u
#define F05_MAX_CHUNKS  ((int)(F05_MAX_FLASH / F05_WRITE_CHUNK) + F05_MAX_BANKS)

struct f05_chunk {
	uint32_t flash_offset;  /* word-aligned destination in flash */
	uint32_t buf_addr;      /* SRAM staging address for this chunk */
	uint32_t len;           /* word-multiple byte count */
};

struct f05_write_plan {
	uint32_t head_pad;      /* bytes before the caller's offset the driver
				 * must pre-read from flash and preserve */
	uint32_t tail_pad;      /* likewise after offset + count */
	int      nchunks;
	struct f05_chunk chunks[F05_MAX_CHUNKS];
};

/* Plan a write of `count` bytes at flash `offset`. Widens to word
 * boundaries, splits at bank boundaries, and caps each chunk at
 * F05_WRITE_CHUNK. Returns 0 on success, -1 if the request is empty,
 * out of range, or would need more than F05_MAX_CHUNKS chunks. */
int f05_plan_write(const struct f05_part *p, uint32_t offset, uint32_t count,
		   struct f05_write_plan *plan);

#endif
