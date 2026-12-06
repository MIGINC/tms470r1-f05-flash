/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Register access for the stub. Every MMIO write goes through F05_WR16 or
 * F05_WR32 and carries a citation comment (docs/provenance.md);
 * tests/lint_citations.py enforces it in the stub C files.
 *
 * Flash control registers are at fm_base + offset (SPNU213B §4.1, Tables
 * 2 and 3; the base is per device, passed in the mailbox). The 16-bit
 * registers sit in the lower half-word of a 32-bit location (§4.2), so on
 * this big-endian part a half-word access would be at offset + 2. The stub
 * uses word accesses throughout, which §4.2 allows: "the upper half-word
 * is indeterminate on read and is ignored on write".
 */
#ifndef F05_HW_H
#define F05_HW_H

#include <stdint.h>

#define F05_RD32(a)     (*(volatile uint32_t *)(uintptr_t)(a))
#define F05_WR32(a, v)  (*(volatile uint32_t *)(uintptr_t)(a) = (uint32_t)(v))
#define F05_WR16(a, v)  (*(volatile uint16_t *)(uintptr_t)(a) = (uint16_t)(v))

/* SPNU213B §4.1, Table 2 (32-bit) and Table 3 (16-bit) offsets. */
#define FM_FMBAC1       0x0000u   /* per bank, §4.6 */
#define FM_FMBAC2       0x0004u   /* per bank, §4.7 */
#define FM_FMBSEA       0x0008u   /* per bank, §4.8 */
#define FM_FMBSEB       0x000Cu   /* per bank, §4.8 */
#define FM_FMBRDY       0x0010u   /* per bank, §4.9 */
#define FM_FMREGOPT     0x1C00u   /* §4.3 */
#define FM_FMBBUSY      0x1C08u   /* §4.4 */
#define FM_FMPKEY       0x1C0Cu   /* §4.5 */
#define FM_FMPRDY       0x2814u   /* §4.10 */
#define FM_FMMAC1       0x3C00u   /* §4.11 */
#define FM_FMMAC2       0x3C04u   /* §4.12 */
#define FM_FMPAGP       0x3C08u   /* §4.13 */
#define FM_FMMSTAT      0x3C0Cu   /* §4.14 */
/* Read-margin note (SPNA091A) §4.1 and §4.2. Its figures give 0x3C12 and
 * 0x0012 (half-word addresses); its Appendix A uses the word addresses
 * 0x3C10 and 0x0010. FMDTR's word address is FMBRDY's (SPNU213B Table 3):
 * bench B1-04 records how the two share it. */
#define FM_FMTCR        0x3C10u
#define FM_FMDTR        0x0010u

/* Bit fields. */
#define FMREGOPT_ENPIPE   (1u << 0)   /* SPNU213B §4.3 */
#define FMREGOPT_READOTP  (1u << 1)
#define FMREGOPT_RDMRGN0  (1u << 2)
#define FMREGOPT_RDMRGN1  (1u << 3)
#define FMBBUSY_PROTL2DIS (1u << 15)  /* §4.4 */
#define FMBAC1_BNKPWR     (3u << 0)   /* §4.6, 11 = active */
#define FMBRDY_BANKRDY    (1u << 5)   /* §4.9 */
#define FMPRDY_PUMPRDY    (1u << 9)   /* §4.10 */
#define FMMAC1_PROTL1DIS  (1u << 15)  /* §4.11 */
#define FMMAC2_PMPPWR     (3u << 3)   /* §4.12, 11 = active */
#define FMMAC2_BANK       (7u << 0)
#define FMMSTAT_SLOCK     (1u << 0)   /* §4.14 */
#define FMMSTAT_3VSTAT    (1u << 3)
#define FMMSTAT_CSTAT     (1u << 4)
#define FMMSTAT_INVDAT    (1u << 5)
#define FMMSTAT_BUSY      (1u << 8)

/* SPNU189H §9.26: GLBCTRL.4 FLCONFIG gives access to the flash control
 * registers. §9.22 CPUPSA, §9.23 PSAENABLE (bit 0 PSADIS, 0 = enabled). */
#define SYS_GLBCTRL       0xFFFFFFDCu
#define GLBCTRL_FLCONFIG  (1u << 4)
#define SYS_CPUPSA        0xFFFFFF40u
#define SYS_PSAENABLE     0xFFFFFF50u
#define SYS_WKEY          0xFFFFFF0Cu   /* SPNU189H §9.13 */
/* SPNU189H §9.24 GCR_N, bits 15:0 "PLL specific". Its address is the
 * start of the SYSTEM block (SPNS004I Table 4, 0xFFFF_FFCC), one word
 * below CLKCNTL (SPNU189H Table 2, 0xFFFF_FFD0). §9.10 RTICNTR. */
#define SYS_GCR_N         0xFFFFFFCCu
#define SYS_RTICNTR       0xFFFFFF00u

/* Margin note §4.1, Table 1: FMTCR test-mode values. */
#define FMTCR_MODE_NORMAL   0x00u
#define FMTCR_MODE_MARGIN0  0x12u
#define FMTCR_MODE_MARGIN1  0x13u

/* SPNU213B §3.3, Table 1: CSM operands. */
#define CSM_PROGRAM         0x0010u
#define CSM_ERASE           0x0020u
#define CSM_CLEAR_STATUS    0x0040u
#define CSM_VALIDATE        0x1000u

/* Upper bound on any busy-wait, in polls. Every wait returns
 * F05_R_TIMEOUT on expiry instead of hanging. */
#define F05_SPIN_MAX        0x00200000u
#define F05_BUSY_RISE_MAX   0x00000400u

void     fm_config_enter(void);
void     fm_config_exit(void);
void     fm_bank_select(uint32_t fm, uint32_t bank);
uint32_t fm_power_active(uint32_t fm, uint32_t bank);  /* F05_R_* */
/* Save / restore FMBAC1 (selected bank) and FMMAC2 around a command. */
uint32_t fm_power_read(uint32_t fm);
void     fm_power_restore(uint32_t fm, uint32_t saved);
void     fm_pipeline_off(uint32_t fm);
/* mode: 0 normal, 1 margin 0, 2 margin 1 (the mailbox psa_mode). Leaves
 * configuration mode off so the caller can read flash. */
uint32_t fm_margin_enter(uint32_t fm, uint32_t bank, uint32_t mode,
			 int via_regopt);                      /* F05_R_* */
void     fm_margin_exit(uint32_t fm, uint32_t bank, int via_regopt);

/* FMREGOPT save and restore around a command sequence. */
uint32_t fm_regopt_read(uint32_t fm);
void     fm_regopt_restore(uint32_t fm, uint32_t saved);

/* Level 1 protection: open (PROTL1DIS = 1, then FMBSEA/B from `bse`) or
 * close (FMBSEA/B = 0, then PROTL1DIS = 0) for the selected bank. */
void     fm_sectors_enable(uint32_t fm, uint32_t bse);
void     fm_sectors_disable(uint32_t fm);

/* Level 2 protection: read each word of key_row and write the matching
 * key to FMPKEY. Configuration mode on. Returns FMBBUSY. */
uint32_t fm_keys_match(uint32_t fm, uint32_t key_row, const uint32_t keys[4]);

/* Non-zero if write access is already enabled (FMBBUSY.PROTL2DIS). */
int fm_keys_enabled(uint32_t fm);

/* Issue a CSM command: operand to `addr`, then (for two-cycle commands)
 * `data` to `addr`. Polls FMMSTAT.BUSY. Returns FMMSTAT, or sets
 * *timeout and returns the last FMMSTAT if BUSY never clears. */
uint32_t fm_cmd(uint32_t fm, uint32_t addr, uint32_t operand,
		uint32_t data, int two_cycle, int *timeout);
uint32_t fm_clear_status(uint32_t fm, uint32_t addr, int *timeout);

/* Analog watchdog key sequence (SPNU189H §5.4). */
void     wdog_feed(void);

/* Write GCR_N (word access). The value's meaning is bench-derived. */
void     sys_gcr_n_write(uint32_t v);

/* start.asm: count n (> 0) down to zero in a two-instruction loop. */
void     f05_spin(uint32_t n);

/* Hardware PSA (CPUPSA) over `nwords` words from `addr`, from `seed`. */
uint32_t hw_psa(uint32_t seed, uint32_t addr, uint32_t nwords);

/* start.asm: seed CPUPSA, enable it, read nwords (> 0) words from addr
 * with no other data access, disable it, return CPUPSA. */
uint32_t f05_psa_loop(uint32_t seed, uint32_t addr, uint32_t nwords);

#endif
