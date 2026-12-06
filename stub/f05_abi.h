/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * stub/f05_abi.h: the mailbox contract between the driver and the stub.
 * Shared verbatim by both; the build copies it into src/.
 *
 * SRAM map (32 KB at 0x00200000):
 *   0x00200040  stub image (must end below the mailbox)
 *   0x00202040  mailbox, 0x80 bytes
 *   0x002020C0  staging buffer, 0x5E00 bytes
 *   0x00207FE0  stack top, grows down
 *
 * On F05_R_PROG_FAIL and the other single-address failures, status[0]
 * holds the failing address and status[1] holds FMMSTAT. On batch
 * failures, status[2] holds the descriptor index.
 *
 * VERIFY (addr, length, data_ptr in staging): on failure status[0] =
 * address, status[1] = word read, status[2] = word expected.
 * BLANK (addr, length): on failure status[0] = address, status[1] = word.
 * PSA (one, psa_mode, seed, flags): status[0] = signature.
 * PSA_BATCH: `length` descriptors at `data_ptr` (in staging), then one
 * signature word per descriptor written after the array.
 * ERASE (one) and ERASE_BATCH (`length` descriptors at data_ptr), and
 * PROGRAM (addr, length, data_ptr in staging, with one.bank / one.bse
 * enabling every sector the range touches), first match the protection
 * keys: each word of key_row is read (which loads the stored key into the
 * flash module; the CPU does not see it, SPNU213B §3.4.2) and the
 * matching word of `keys` is written to FMPKEY. A blank part has keys of
 * all ones (§3.4.2). PROGRAM writes clamp_count.
 * PSA and PSA_BATCH skip words inside the guard rows, carrying the
 * signature across the gap, so they match the host per-sector map.
 * CLOCK (addr = GCR_N value, length = spin loops, flags): see F05_OP_CLOCK.
 */
#ifndef F05_ABI_H
#define F05_ABI_H

#include <stdint.h>

#define F05_STUB_BASE        0x00200040u
#define F05_ABI_VERSION      2u
#define F05_MAILBOX          0x00202040u
#define F05_STAGING          0x002020C0u
#define F05_STAGING_SIZE     0x5E00u
#define F05_STACK_TOP        0x00207FE0u

struct f05_desc {               /* one sector, or one range, to act on   */
	uint32_t addr;          /* device address (sector base for erase) */
	uint32_t len;           /* bytes, multiple of 4                   */
	uint32_t bank;          /* FMMAC2.BANK value, 0..7                */
	uint32_t bse;           /* FMBSEA | (FMBSEB << 16), sector enables */
};                              /* 16 bytes */

struct f05_mailbox {
	uint32_t op;            /* +0x00 F05_OP_*                          */
	uint32_t addr;          /* +0x04 single-op address / batch: unused */
	uint32_t length;        /* +0x08 bytes / batch: descriptor count   */
	uint32_t data_ptr;      /* +0x0C program source / batch: desc array */
	uint32_t result;        /* +0x10 F05_R_*                           */
	uint32_t status[4];     /* +0x14 op-specific (FMMSTAT, sig, idx…)  */
	uint32_t magic;         /* +0x24 F05_MAGIC_DONE when finished      */
	uint32_t abi_version;   /* +0x28 written by the stub on every op   */
	uint32_t flags;         /* +0x2C F05_F_*                           */
	uint32_t psa_mode;      /* +0x30 0 normal, 1 margin0, 2 margin1    */
	uint32_t seed;          /* +0x34 PSA seed                          */
	uint32_t clamp_count;   /* +0x38 key-row words clamped this op     */
	uint32_t fmmstat;       /* +0x3C last FMMSTAT seen                 */
	struct f05_desc one;    /* +0x40 descriptor for single-sector ops  */
	uint32_t guard[2][2];   /* +0x50 two {base,len} key-row guards     */
	uint32_t fm_base;       /* +0x60 flash control base (0xFFE88000)   */
	uint32_t key_row;       /* +0x64 address of the FMPKEY row         */
	uint32_t keys[4];       /* +0x68 keys to write to FMPKEY           */
	uint32_t reserved[2];   /* +0x78..+0x7F, zero                      */
};

#define F05_OP_ERASE        0u
#define F05_OP_PROGRAM      1u
#define F05_OP_VERIFY       2u
#define F05_OP_BLANK        3u
#define F05_OP_PING         4u
#define F05_OP_ERASE_BATCH  5u
#define F05_OP_PSA          6u
#define F05_OP_PSA_BATCH    7u
#define F05_OP_VALIDATE     8u  /* new: CSM validate sector, alone */
#define F05_OP_KEYMATCH     9u  /* new: match `keys` against key_row
                                   with FMMAC2.BANK = one.bank;
                                   status[0] = FMBBUSY after the match,
                                   status[1] = FMBBUSY before it */
#define F05_OP_CLOCK       10u  /* new: GCR_N write and clock measurement.
                                   With F05_F_CLOCK_SET, write `addr` to
                                   GCR_N. Then spin `length` loops.
                                   status[0] = GCR_N before, [1] = GCR_N
                                   after, [2]/[3] = RTICNTR before/after
                                   the spin. */

#define F05_OP_READ        11u  /* new: copy one.addr/one.len (in one
                                   bank, len <= staging) to F05_STAGING,
                                   read in psa_mode (0/1/2) like PSA */

#define F05_F_KEYS_ALLOW    (1u << 0) /* do not clamp guard rows        */
#define F05_F_SW_PSA        (1u << 1) /* software PSA over CPU reads    */
#define F05_F_MARGIN_REGOPT (1u << 2) /* margin via FMREGOPT, not FMTCR */
#define F05_F_CLOCK_SET     (1u << 3) /* OP_CLOCK: write GCR_N first     */

#define F05_MAGIC_DONE      0xCAFEBABEu
#define F05_RESULT_UNRUN    0xDEADBEE0u
/* Result codes: keep the old values where the meaning is the same. */
#define F05_R_OK            0x00000000u
#define F05_R_KEY_FAIL      0xBADBADBAu
#define F05_R_BAD_OP        0xBAD09000u
#define F05_R_BAD_DESC      0xBAD5EC70u
#define F05_R_ERASE_FAIL    0xE7A5EBADu
#define F05_R_PROG_FAIL     0x9209BADDu
#define F05_R_VERIFY_FAIL   0x9E81FBADu
#define F05_R_BLANK_FAIL    0xB1A4FBADu
#define F05_R_DEPLETED      0xDE91E7EDu /* new: validate sector failed  */
#define F05_R_INVDAT        0x1BADDA7Au /* new: FMMSTAT.INVDAT on program */
#define F05_R_SLOCK         0x5E0C4ED0u /* new: FMMSTAT.SLOCK            */
#define F05_R_VDD3V         0x3B0057A7u /* new: FMMSTAT.3VSTAT           */
#define F05_R_TIMEOUT       0x7140E047u /* new: BUSY never cleared       */

/* Compile-time layout checks (C99, no _Static_assert). */
typedef char f05_abi_desc_is_16[(sizeof(struct f05_desc) == 16) ? 1 : -1];
typedef char f05_abi_mailbox_is_128[(sizeof(struct f05_mailbox) == 0x80) ? 1 : -1];
/* The stack lives between the end of staging (0x00207EC0) and
 * F05_STACK_TOP: 0x120 bytes. The stub is shallow and must stay so. */
#define F05_STACK_BYTES      (F05_STACK_TOP - (F05_STAGING + F05_STAGING_SIZE))
typedef char f05_abi_staging_follows_mailbox[
	(F05_STAGING == F05_MAILBOX + 0x80u) ? 1 : -1];
typedef char f05_abi_stack_at_least_256[(F05_STACK_BYTES >= 0x100u) ? 1 : -1];

#endif
