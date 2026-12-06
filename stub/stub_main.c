/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Stub entry from start.asm: read the mailbox, dispatch one op, write the
 * result, and write the magic word last. See f05_abi.h for the contract.
 * Register access is in f05_hw.c; pure logic is in f05_logic.c.
 */
#include <stdint.h>
#include "f05_abi.h"
#include "f05_hw.h"
#include "f05_logic.h"

#define MB ((volatile struct f05_mailbox *)F05_MAILBOX)

void stub_main(void);

static uint32_t cpu_read(uint32_t addr)
{
	return *(volatile const uint32_t *)(uintptr_t)addr;
}

/* Mailbox guards, copied out of volatile memory. */
static uint32_t g_guard[2][2];
#define GUARDS ((const uint32_t (*)[2])g_guard)

static uint32_t op_verify(void)
{
	uint32_t addr = MB->addr, len = MB->length, src = MB->data_ptr;
	uint32_t off;

	if ((addr | len | src) & 3u || len == 0u)
		return F05_R_BAD_DESC;
	if (src < F05_STAGING || len > F05_STAGING_SIZE ||
	    src - F05_STAGING > F05_STAGING_SIZE - len)
		return F05_R_BAD_DESC;
	for (off = 0u; off < len; off += 4u) {
		uint32_t got = cpu_read(addr + off);
		uint32_t want = cpu_read(src + off);
		if (got != want) {
			MB->status[0] = addr + off;
			MB->status[1] = got;
			MB->status[2] = want;
			return F05_R_VERIFY_FAIL;
		}
	}
	return F05_R_OK;
}

static uint32_t op_blank(void)
{
	uint32_t addr = MB->addr, len = MB->length, off;

	if ((addr | len) & 3u || len == 0u)
		return F05_R_BAD_DESC;
	for (off = 0u; off < len; off += 4u) {
		uint32_t got = cpu_read(addr + off);
		if (got != 0xFFFFFFFFu) {
			MB->status[0] = addr + off;
			MB->status[1] = got;
			return F05_R_BLANK_FAIL;
		}
	}
	return F05_R_OK;
}

/* Hardware PSA over [addr, addr+len), skipping guard-row words with the
 * signature carried across each gap. */
static uint32_t hw_psa_guarded(uint32_t sig, uint32_t addr, uint32_t len)
{
	uint32_t off = 0u, run = 0u;

	while (off < len) {
		if (f05_guarded(GUARDS, addr + off)) {
			sig = hw_psa(sig, addr + run, (off - run) / 4u);
			off += 4u;
			run = off;
			continue;
		}
		off += 4u;
	}
	return hw_psa(sig, addr + run, (len - run) / 4u);
}

/* PSA of one descriptor in the mailbox's mode and mechanism. */
static uint32_t psa_one(const struct f05_desc *d, uint32_t *sig)
{
	uint32_t fm = MB->fm_base, flags = MB->flags, mode = MB->psa_mode;
	int regopt = (flags & F05_F_MARGIN_REGOPT) != 0u;
	uint32_t r;

	if (!f05_desc_ok(d, 8u))
		return F05_R_BAD_DESC;
	r = fm_margin_enter(fm, d->bank, mode, regopt);
	if (r != F05_R_OK)
		return r;
	if (flags & F05_F_SW_PSA)
		*sig = f05_psa_range(MB->seed, cpu_read, d->addr, d->len, GUARDS);
	else
		*sig = hw_psa_guarded(MB->seed, d->addr, d->len);
	if (mode != 0u)
		fm_margin_exit(fm, d->bank, regopt);
	return F05_R_OK;
}

static uint32_t op_psa(void)
{
	struct f05_desc d;
	uint32_t sig = 0u, r;

	d.addr = MB->one.addr;
	d.len  = MB->one.len;
	d.bank = MB->one.bank;
	d.bse  = MB->one.bse;
	r = psa_one(&d, &sig);
	MB->status[0] = sig;
	return r;
}

/* `length` descriptors at `data_ptr` (in staging); one signature word per
 * descriptor is written after the descriptor array. */
static uint32_t op_psa_batch(void)
{
	uint32_t n = MB->length, base = MB->data_ptr, i;
	const volatile struct f05_desc *dv;
	volatile uint32_t *sigs;

	if (n == 0u || n > F05_STAGING_SIZE / 20u || (base & 3u) ||
	    base < F05_STAGING ||
	    base - F05_STAGING > F05_STAGING_SIZE - 20u * n)
		return F05_R_BAD_DESC;
	dv = (const volatile struct f05_desc *)(uintptr_t)base;
	sigs = (volatile uint32_t *)(uintptr_t)(base + 16u * n);
	for (i = 0u; i < n; i++) {
		struct f05_desc d;
		uint32_t sig = 0u, r;

		d.addr = dv[i].addr;
		d.len  = dv[i].len;
		d.bank = dv[i].bank;
		d.bse  = dv[i].bse;
		r = psa_one(&d, &sig);
		if (r != F05_R_OK) {
			MB->status[2] = i;
			return r;
		}
		sigs[i] = sig;
	}
	return F05_R_OK;
}

/* SPNU213B §4.14: map FMMSTAT after a command to a result code. */
static uint32_t status_result(uint32_t st, uint32_t fail)
{
	if (st & FMMSTAT_SLOCK)
		return F05_R_SLOCK;
	if (st & FMMSTAT_3VSTAT)
		return F05_R_VDD3V;
	if (st & FMMSTAT_INVDAT)
		return F05_R_INVDAT;
	if (st & FMMSTAT_CSTAT)
		return fail;
	return F05_R_OK;
}

static void keys_from_mailbox(uint32_t keys[4])
{
	keys[0] = MB->keys[0];
	keys[1] = MB->keys[1];
	keys[2] = MB->keys[2];
	keys[3] = MB->keys[3];
}

/* Saved state restored by cmd_end(). */
static uint32_t g_regopt, g_power;

/* SPNU213B §3.3.1 steps 1-5, in its order: (1) configuration mode,
 * (2) bank select, (3) sector enables, (4) protection keys, (5) READOTP
 * clear (with ENPIPE, §4.3 note). Bank power is made active with the
 * bank select. On success the caller issues commands, then cmd_end(). */
static uint32_t cmd_begin(uint32_t fm, uint32_t bank, uint32_t bse)
{
	uint32_t keys[4], r;

	fm_config_enter();
	g_regopt = fm_regopt_read(fm);
	fm_bank_select(fm, bank);
	g_power = fm_power_read(fm);
	r = fm_power_active(fm, bank);
	if (r != F05_R_OK)
		return r;
	fm_sectors_enable(fm, bse);
	/* SPNU213B §3.4.2: once all four keys match, the module stays enabled
	 * for the rest of the session even if the stored keys change. A
	 * re-match after an op that wrote or erased the key row would compare
	 * against the new stored keys and fail, so match only when not
	 * already enabled (bench B3-08). */
	if (!fm_keys_enabled(fm)) {
		keys_from_mailbox(keys);
		if (!(fm_keys_match(fm, MB->key_row, keys) & FMBBUSY_PROTL2DIS))
			return F05_R_KEY_FAIL;
	}
	fm_pipeline_off(fm);
	return F05_R_OK;
}

static void cmd_end(uint32_t fm)
{
	fm_sectors_disable(fm);
	fm_power_restore(fm, g_power);
	fm_regopt_restore(fm, g_regopt);
	fm_config_exit();
}

/* Validate sector (SPNU213B §3.3.7) on an already set-up bank. The guide
 * does not say what the second write cycle carries; data 0xFFFF at an
 * address in the sector is accepted and gives a correct result (bench
 * B2-03). */
static uint32_t validate(uint32_t fm, uint32_t addr)
{
	int to = 0;
	uint32_t st;

	(void)fm_clear_status(fm, addr, &to);
	st = fm_cmd(fm, addr, CSM_VALIDATE, 0xFFFFu, 1, &to);
	MB->fmmstat = st;
	if (to)
		return F05_R_TIMEOUT;
	return status_result(st, F05_R_DEPLETED);
}

/* Erase one sector, then validate it. Path A: documented commands only,
 * no retry, no compaction. */
static uint32_t erase_one(const struct f05_desc *d)
{
	uint32_t fm = MB->fm_base, r, st;
	int to = 0;

	if (!f05_desc_ok(d, 8u))
		return F05_R_BAD_DESC;
	r = cmd_begin(fm, d->bank, d->bse);
	if (r == F05_R_OK) {
		(void)fm_clear_status(fm, d->addr, &to);
		/* Erase: operand, then any data within the sector (§3.3.3). */
		st = fm_cmd(fm, d->addr, CSM_ERASE, 0xFFFFu, 1, &to);
		MB->fmmstat = st;
		MB->status[1] = st;
		r = to ? F05_R_TIMEOUT : status_result(st, F05_R_ERASE_FAIL);
		if (r == F05_R_OK)
			r = validate(fm, d->addr);
	}
	cmd_end(fm);
	if (r != F05_R_OK)
		MB->status[0] = d->addr;
	return r;
}

static uint32_t op_erase(void)
{
	struct f05_desc d;

	d.addr = MB->one.addr;
	d.len  = MB->one.len;
	d.bank = MB->one.bank;
	d.bse  = MB->one.bse;
	return erase_one(&d);
}

static uint32_t op_erase_batch(void)
{
	uint32_t n = MB->length, base = MB->data_ptr, i;
	const volatile struct f05_desc *dv;

	if (n == 0u || n > F05_STAGING_SIZE / 16u || (base & 3u) ||
	    base < F05_STAGING ||
	    base - F05_STAGING > F05_STAGING_SIZE - 16u * n)
		return F05_R_BAD_DESC;
	dv = (const volatile struct f05_desc *)(uintptr_t)base;
	for (i = 0u; i < n; i++) {
		struct f05_desc d;
		uint32_t r;

		d.addr = dv[i].addr;
		d.len  = dv[i].len;
		d.bank = dv[i].bank;
		d.bse  = dv[i].bse;
		r = erase_one(&d);
		if (r != F05_R_OK) {
			MB->status[2] = i;
			return r;
		}
	}
	return F05_R_OK;
}

static uint32_t op_validate(void)
{
	uint32_t fm = MB->fm_base, r;
	struct f05_desc d;

	d.addr = MB->one.addr;
	d.len  = MB->one.len;
	d.bank = MB->one.bank;
	d.bse  = MB->one.bse;
	if (!f05_desc_ok(&d, 8u))
		return F05_R_BAD_DESC;
	r = cmd_begin(fm, d.bank, d.bse);
	if (r == F05_R_OK)
		r = validate(fm, d.addr);
	cmd_end(fm);
	if (r != F05_R_OK)
		MB->status[0] = d.addr;
	return r;
}

/* Program `length` bytes from staging at data_ptr to flash at addr, one
 * half-word per command (SPNU213B §3.3.2 note). Half-words of 0xFFFF are
 * skipped: they are already erased. The big-endian part holds the high
 * half-word of each word at addr and the low one at addr + 2. */
static uint32_t op_program(void)
{
	uint32_t fm = MB->fm_base, addr = MB->addr, len = MB->length;
	uint32_t src = MB->data_ptr, r, off, nwords;
	volatile uint32_t *buf;
	int to = 0;

	if ((addr | len | src) & 3u || len == 0u ||
	    src < F05_STAGING || len > F05_STAGING_SIZE ||
	    src - F05_STAGING > F05_STAGING_SIZE - len ||
	    MB->one.bse == 0u || MB->one.bank >= 8u)
		return F05_R_BAD_DESC;

	nwords = len / 4u;
	buf = (volatile uint32_t *)(uintptr_t)src;
	{
		uint32_t i, n = 0u;
		for (i = 0u; i < nwords; i++) {
			uint32_t w = buf[i];
			n += f05_clamp(GUARDS, addr + 4u * i, &w, 1u,
				       (MB->flags & F05_F_KEYS_ALLOW) != 0u);
			buf[i] = w;
		}
		MB->clamp_count = n;
	}

	r = cmd_begin(fm, MB->one.bank, MB->one.bse);
	if (r == F05_R_OK) {
		(void)fm_clear_status(fm, addr, &to);
		for (off = 0u; off < len && r == F05_R_OK; off += 2u) {
			uint32_t w = buf[off / 4u];
			uint32_t h = (off & 2u) ? (w & 0xFFFFu) : (w >> 16);
			uint32_t st;

			if (h == 0xFFFFu)
				continue;
			st = fm_cmd(fm, addr + off, CSM_PROGRAM, h, 1, &to);
			MB->fmmstat = st;
			r = to ? F05_R_TIMEOUT : status_result(st, F05_R_PROG_FAIL);
			if (r != F05_R_OK) {
				MB->status[0] = addr + off;
				MB->status[1] = st;
			}
		}
	}
	cmd_end(fm);
	if (r != F05_R_OK)
		return r;

	for (off = 0u; off < len; off += 4u) {
		uint32_t got = cpu_read(addr + off), want = buf[off / 4u];
		if (got != want) {
			MB->status[0] = addr + off;
			MB->status[1] = got;
			MB->status[2] = want;
			return F05_R_VERIFY_FAIL;
		}
	}
	return F05_R_OK;
}

static uint32_t op_keymatch(void)
{
	uint32_t fm = MB->fm_base, keys[4], bb, mac2;

	if (MB->one.bank >= 8u)
		return F05_R_BAD_DESC;
	keys_from_mailbox(keys);
	fm_config_enter();
	mac2 = F05_RD32(fm + FM_FMMAC2) & 0xFFFFu;
	MB->status[1] = F05_RD32(fm + FM_FMBBUSY);
	fm_bank_select(fm, MB->one.bank);
	bb = fm_keys_match(fm, MB->key_row, keys);
	fm_bank_select(fm, mac2 & FMMAC2_BANK);
	fm_config_exit();
	MB->status[0] = bb;
	return (bb & FMBBUSY_PROTL2DIS) ? F05_R_OK : F05_R_KEY_FAIL;
}

/* Copy a range to staging, read in the mailbox's mode, for margin dumps. */
static uint32_t op_read(void)
{
	uint32_t fm = MB->fm_base, mode = MB->psa_mode, off;
	int regopt = (MB->flags & F05_F_MARGIN_REGOPT) != 0u;
	volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)F05_STAGING;
	struct f05_desc d;
	uint32_t r;

	d.addr = MB->one.addr;
	d.len  = MB->one.len;
	d.bank = MB->one.bank;
	d.bse  = MB->one.bse;
	if (!f05_desc_ok(&d, 8u) || d.len > F05_STAGING_SIZE)
		return F05_R_BAD_DESC;
	r = fm_margin_enter(fm, d.bank, mode, regopt);
	if (r != F05_R_OK)
		return r;
	for (off = 0u; off < d.len; off += 4u)
		dst[off / 4u] = cpu_read(d.addr + off);
	if (mode != 0u)
		fm_margin_exit(fm, d.bank, regopt);
	return F05_R_OK;
}

static uint32_t op_clock(void)
{
	MB->status[0] = F05_RD32(SYS_GCR_N) & 0xFFFFu;
	if (MB->flags & F05_F_CLOCK_SET)
		sys_gcr_n_write(MB->addr);
	MB->status[1] = F05_RD32(SYS_GCR_N) & 0xFFFFu;
	MB->status[2] = F05_RD32(SYS_RTICNTR);
	if (MB->length != 0u)
		f05_spin(MB->length);
	MB->status[3] = F05_RD32(SYS_RTICNTR);
	return F05_R_OK;
}

/* Reads with pipeline mode on can return stale pipeline-buffer data:
 * bench B1-07 saw word 0x0004 read as 0 after a margin op, and never with
 * ENPIPE clear. SPNU213B §4.3 warns that the buffers can become
 * inconsistent with memory. Every op that touches the array therefore
 * runs in standard read mode, and FMREGOPT is restored afterwards.
 * Standard read mode needs SYSCLK at 24 MHz or less (SPNU213B §4.3). On
 * parts with gcr_n_div the driver divides SYSCLK by 4 for the run (bench
 * B1-10); on any other part the driver warns and the user must hold the
 * clock within that limit. */
static uint32_t g_outer_regopt, g_outer_bank;

/* The margin and command paths select banks; the bank the firmware had
 * selected in FMMAC2 is put back too (bench B1-04 saw it left at 1). */
static void array_access_begin(uint32_t fm)
{
	fm_config_enter();
	g_outer_regopt = fm_regopt_read(fm);
	g_outer_bank = F05_RD32(fm + FM_FMMAC2) & FMMAC2_BANK;
	fm_pipeline_off(fm);
	fm_config_exit();
}

static void array_access_end(uint32_t fm)
{
	fm_config_enter();
	fm_regopt_restore(fm, g_outer_regopt);
	fm_bank_select(fm, g_outer_bank);
	fm_config_exit();
}

void stub_main(void)
{
	uint32_t result, op = MB->op;
	int array = op != F05_OP_PING && op != F05_OP_CLOCK &&
		    op != F05_OP_KEYMATCH;

	MB->abi_version = F05_ABI_VERSION;
	MB->result = F05_R_BAD_OP;
	MB->clamp_count = 0u;
	g_guard[0][0] = MB->guard[0][0];
	g_guard[0][1] = MB->guard[0][1];
	g_guard[1][0] = MB->guard[1][0];
	g_guard[1][1] = MB->guard[1][1];

	if (array)
		array_access_begin(MB->fm_base);
	switch (op) {
	case F05_OP_PING:
		result = F05_R_OK;
		break;
	case F05_OP_VERIFY:
		result = op_verify();
		break;
	case F05_OP_BLANK:
		result = op_blank();
		break;
	case F05_OP_PSA:
		result = op_psa();
		break;
	case F05_OP_PSA_BATCH:
		result = op_psa_batch();
		break;
	case F05_OP_ERASE:
		result = op_erase();
		break;
	case F05_OP_ERASE_BATCH:
		result = op_erase_batch();
		break;
	case F05_OP_PROGRAM:
		result = op_program();
		break;
	case F05_OP_VALIDATE:
		result = op_validate();
		break;
	case F05_OP_KEYMATCH:
		result = op_keymatch();
		break;
	case F05_OP_READ:
		result = op_read();
		break;
	case F05_OP_CLOCK:
		result = op_clock();
		break;
	default:
		result = F05_R_BAD_OP;
		break;
	}

	if (array)
		array_access_end(MB->fm_base);
	MB->result = result;
	MB->magic = F05_MAGIC_DONE;
}
