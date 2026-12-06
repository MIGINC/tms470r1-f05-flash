/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Every flash and system register access of the stub. Each write cites
 * its source (docs/provenance.md). Abbreviations:
 *   SPNU213B  TMS470R1x F05 Flash Reference Guide
 *   SPNU189H  TMS470R1x System Module Reference Guide
 *   SPNA091A  Using Read Margin Modes in TMS470 F05 Flash Microcontrollers
 */
#include "f05_abi.h"
#include "f05_hw.h"

#define FM(fm, off) ((fm) + (off))

void fm_config_enter(void)
{
	uint32_t g = F05_RD32(SYS_GLBCTRL);

	/* SPNU189H §9.26 FLCONFIG; SPNU213B §4.2, §3.3.1(1). The other
	 * bits are PLL-specific and are written back unchanged. */
	F05_WR32(SYS_GLBCTRL, g | GLBCTRL_FLCONFIG);
}

void fm_config_exit(void)
{
	uint32_t g = F05_RD32(SYS_GLBCTRL);

	/* SPNU189H §9.26 FLCONFIG cleared: flash registers inaccessible. */
	F05_WR32(SYS_GLBCTRL, g & ~GLBCTRL_FLCONFIG);
}

void fm_bank_select(uint32_t fm, uint32_t bank)
{
	uint32_t v = F05_RD32(FM(fm, FM_FMMAC2)) & 0xFFFFu;

	v = (v & ~FMMAC2_BANK) | (bank & FMMAC2_BANK);
	/* SPNU213B §4.12 BANK[2:0]; §3.3.1(2). */
	F05_WR32(FM(fm, FM_FMMAC2), v);
}

uint32_t fm_power_read(uint32_t fm)
{
	/* Bank-local FMBAC1 (selected bank) in the low half, FMMAC2 high. */
	return (F05_RD32(FM(fm, FM_FMBAC1)) & 0xFFFFu) |
	       (F05_RD32(FM(fm, FM_FMMAC2)) << 16);
}

void fm_power_restore(uint32_t fm, uint32_t saved)
{
	/* SPNU213B §4.6: the bank's fallback power mode as it was. */
	F05_WR32(FM(fm, FM_FMBAC1), saved & 0xFFFFu);
	/* SPNU213B §4.12: PMPPWR and BANK as they were. */
	F05_WR32(FM(fm, FM_FMMAC2), saved >> 16);
}

uint32_t fm_power_active(uint32_t fm, uint32_t bank)
{
	uint32_t v, n;

	fm_bank_select(fm, bank);
	v = F05_RD32(FM(fm, FM_FMBAC1)) & 0xFFFFu;
	/* SPNU213B §4.6 BNKPWR = 11, active (also the reset default). */
	F05_WR32(FM(fm, FM_FMBAC1), v | FMBAC1_BNKPWR);
	v = F05_RD32(FM(fm, FM_FMMAC2)) & 0xFFFFu;
	/* SPNU213B §4.12 PMPPWR = 11, active (also the reset default). */
	F05_WR32(FM(fm, FM_FMMAC2), v | FMMAC2_PMPPWR);

	/* SPNU213B §4.9 BANKRDY, §4.10 PUMPRDY. */
	for (n = 0u; n < F05_SPIN_MAX; n++) {
		if ((F05_RD32(FM(fm, FM_FMBRDY)) & FMBRDY_BANKRDY) &&
		    (F05_RD32(FM(fm, FM_FMPRDY)) & FMPRDY_PUMPRDY))
			return F05_R_OK;
	}
	return F05_R_TIMEOUT;
}

void fm_pipeline_off(uint32_t fm)
{
	uint32_t v = F05_RD32(FM(fm, FM_FMREGOPT));

	/* SPNU213B §4.3 ENPIPE = 0 and READOTP = 0: command writes need
	 * standard read mode (§4.3 note) and READOTP clear (§3.3.1(5)).
	 * Bit 4 is reserved and written as read; bits 31:6 ignore writes. */
	F05_WR32(FM(fm, FM_FMREGOPT), v & ~(FMREGOPT_ENPIPE | FMREGOPT_READOTP));
}

uint32_t fm_margin_enter(uint32_t fm, uint32_t bank, uint32_t mode,
			 int via_regopt)
{
	uint32_t v;

	if (mode > 2u)
		return F05_R_BAD_DESC;
	if (mode == 0u)
		return F05_R_OK;

	fm_config_enter();
	fm_bank_select(fm, bank);
	if (via_regopt) {
		v = F05_RD32(FM(fm, FM_FMREGOPT)) & 0x3Fu;
		v &= ~(FMREGOPT_RDMRGN0 | FMREGOPT_RDMRGN1);
		v |= (mode == 1u) ? FMREGOPT_RDMRGN0 : FMREGOPT_RDMRGN1;
		/* SPNU213B §4.3 RDMRGN0 (bit 2) / RDMRGN1 (bit 3). */
		F05_WR32(FM(fm, FM_FMREGOPT), v);
	} else {
		/* SPNA091A §4.1 Table 1: 15:14 = 00, write-enable code 101,
		 * Enable TCR = 1, 9:6 = 1111, test mode 0x12 / 0x13; §3.3. */
		F05_WR32(FM(fm, FM_FMTCR), 0x2FC0u |
			 ((mode == 1u) ? FMTCR_MODE_MARGIN0 : FMTCR_MODE_MARGIN1));
		/* SPNA091A §4.2 Table 2: bit 2 TE = 0 (test applied), bits 3,
		 * 1, 0 written as 1, bit 4 as 0; per bank (FMMAC2 above). */
		F05_WR32(FM(fm, FM_FMDTR), 0x000Bu);
	}
	fm_config_exit();
	return F05_R_OK;
}

void fm_margin_exit(uint32_t fm, uint32_t bank, int via_regopt)
{
	uint32_t v;

	fm_config_enter();
	fm_bank_select(fm, bank);
	if (via_regopt) {
		v = F05_RD32(FM(fm, FM_FMREGOPT)) & 0x3Fu;
		/* SPNU213B §4.3: clear RDMRGN0 and RDMRGN1. */
		F05_WR32(FM(fm, FM_FMREGOPT),
			 v & ~(FMREGOPT_RDMRGN0 | FMREGOPT_RDMRGN1));
	} else {
		/* SPNA091A §4.2: TE = 1, test mode disabled. §3.3 order. */
		F05_WR32(FM(fm, FM_FMDTR), 0x000Fu);
		/* SPNA091A §3.3 and §4.1: leave test mode (9:6 = 1111 only). */
		F05_WR32(FM(fm, FM_FMTCR), 0x03C0u);
	}
	fm_config_exit();
}

uint32_t fm_regopt_read(uint32_t fm)
{
	return F05_RD32(FM(fm, FM_FMREGOPT)) & 0x3Fu;
}

void fm_regopt_restore(uint32_t fm, uint32_t saved)
{
	/* SPNU213B §4.3: restore ENPIPE, READOTP and the margin bits as they
	 * were before the command sequence. */
	F05_WR32(FM(fm, FM_FMREGOPT), saved & 0x3Fu);
}

void fm_sectors_enable(uint32_t fm, uint32_t bse)
{
	uint32_t v = F05_RD32(FM(fm, FM_FMMAC1)) & 0xFFFFu;

	/* SPNU213B §4.11 PROTL1DIS = 1: allows writes to FMBSEA/B (§4.8). */
	F05_WR32(FM(fm, FM_FMMAC1), v | FMMAC1_PROTL1DIS);
	/* SPNU213B §4.8 BSE[15:0]; §3.3.1(3). */
	F05_WR32(FM(fm, FM_FMBSEA), bse & 0xFFFFu);
	/* SPNU213B §4.8 BSE[31:16]. */
	F05_WR32(FM(fm, FM_FMBSEB), bse >> 16);
}

void fm_sectors_disable(uint32_t fm)
{
	uint32_t v;

	/* SPNU213B §4.8, §3.4.1: all sectors protected again. */
	F05_WR32(FM(fm, FM_FMBSEA), 0u);
	/* SPNU213B §4.8. */
	F05_WR32(FM(fm, FM_FMBSEB), 0u);
	v = F05_RD32(FM(fm, FM_FMMAC1)) & 0xFFFFu;
	/* SPNU213B §4.11 PROTL1DIS = 0. */
	F05_WR32(FM(fm, FM_FMMAC1), v & ~FMMAC1_PROTL1DIS);
}

uint32_t fm_keys_match(uint32_t fm, uint32_t key_row, const uint32_t keys[4])
{
	uint32_t i;

	for (i = 0u; i < 4u; i++) {
		/* SPNU213B §3.4.2: a normal read of the key address loads the
		 * stored key into the control logic (the value read is not the
		 * key); the matching key then goes to FMPKEY in configuration
		 * mode. Read and write back to back in configuration mode, as
		 * SPNA091A §3.1.1 does. */
		(void)F05_RD32(key_row + 4u * i);
		/* SPNU213B §3.4.2, §4.5 FMPKEY. */
		F05_WR32(FM(fm, FM_FMPKEY), keys[i]);
	}
	/* SPNU213B §4.4: PROTL2DIS set when all four keys matched. */
	return F05_RD32(FM(fm, FM_FMBBUSY));
}

void wdog_feed(void)
{
	/* SPNU189H §5.4, §9.13 Table 27: 0xE5 then 0xA3 discharges the
	 * analog watchdog capacitor. Any other value resets the device. */
	F05_WR32(SYS_WKEY, 0xE5u);
	/* SPNU189H §9.13: second half of the key sequence. */
	F05_WR32(SYS_WKEY, 0xA3u);
}

/* SPNU213B §4.4: PROTL2DIS stays set until a reset or a mismatching
 * FMPKEY write (§3.4.2). Read only. */
int fm_keys_enabled(uint32_t fm)
{
	return (F05_RD32(FM(fm, FM_FMBBUSY)) & FMBBUSY_PROTL2DIS) != 0u;
}

uint32_t fm_cmd(uint32_t fm, uint32_t addr, uint32_t operand,
		uint32_t data, int two_cycle, int *timeout)
{
	uint32_t st = 0u, n;

	/* SPNU213B §3.3.1(6), Table 1: the operand to a flash location. */
	F05_WR16(addr, operand);
	if (two_cycle) {
		/* SPNU213B §3.3.1(7): the data half-word to the target. */
		F05_WR16(addr, data);
	}
	/* SPNU213B §3.3: BUSY rises on every command except clear status.
	 * Wait (briefly, bounded) for it to rise so a late BUSY is not read
	 * as completion; a command that already finished is not an error. */
	if (operand != CSM_CLEAR_STATUS) {
		for (n = 0u; n < F05_BUSY_RISE_MAX; n++) {
			st = F05_RD32(FM(fm, FM_FMMSTAT)) & 0xFFFFu;
			if (st & FMMSTAT_BUSY)
				break;
		}
	}
	/* SPNU213B §4.14: BUSY (bit 8) clears when the command is done. An
	 * erase can take seconds, so the watchdog is fed while waiting. */
	for (n = 0u; n < F05_SPIN_MAX; n++) {
		if ((n & 0xFFFu) == 0u)
			wdog_feed();
		st = F05_RD32(FM(fm, FM_FMMSTAT)) & 0xFFFFu;
		if (!(st & FMMSTAT_BUSY))
			return st;
	}
	*timeout = 1;
	return st;
}

uint32_t fm_clear_status(uint32_t fm, uint32_t addr, int *timeout)
{
	/* SPNU213B §3.3.5: one write cycle, any flash location. */
	return fm_cmd(fm, addr, CSM_CLEAR_STATUS, 0u, 0, timeout);
}

void sys_gcr_n_write(uint32_t v)
{
	/* SPNU189H §9.24 GCR_N at the SYSTEM base, SPNS004I Table 4. Which
	 * value gives which SYSCLK is measured, not documented: bench B1-10,
	 * which covers 0x60 to 0x63 only. The driver writes only bits 1:0 =
	 * 10; any other value comes from the `clock` bench command. */
	F05_WR32(SYS_GCR_N, v & 0xFFFFu);
}

uint32_t hw_psa(uint32_t seed, uint32_t addr, uint32_t nwords)
{
	if (nwords == 0u)
		return seed;
	/* SPNU189H §8, §9.22, §9.23; sequence in start.asm. */
	return f05_psa_loop(seed, addr, nwords);
}
