// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * TMS470R1 F05 flash driver.
 *
 * Loads a small stub into SRAM at 0x00200040 and drives it through a
 * mailbox at 0x00202040 (ABI v2, stub/f05_abi.h). The stub issues the
 * flash module's documented command state machine (SPNU213B §3.3). The
 * part (sector map, flash control base, key rows) comes from the table in
 * tms470r1f05_layout.c, selected on the `flash bank` line.
 *
 * Provenance: docs/provenance.md. Bench record: docs/bench.md.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <stddef.h>

#include "imp.h"
#include <helper/binarybuffer.h>
#include <helper/time_support.h>
#include <target/arm.h>
#include <target/algorithm.h>
#include <target/register.h>
#include <target/breakpoints.h>
#include <target/image.h>

#include "tms470r1f05_layout.h"
#include "tms470r1f05_keys.h"
#include "tms470r1f05_psa.h"
#include "tms470r1f05_stub.inc"

#if F05_STUB_ABI != F05_ABI_VERSION
#error "tms470r1f05_stub.inc was built against a different f05_abi.h"
#endif

/* Mailbox field addresses. */
#define MB(field)  (F05_MAILBOX + (uint32_t)offsetof(struct f05_mailbox, field))

/* System module registers used by bring-up (SPNU189H). */
#define SYS_WKEY      0xFFFFFF0Cu   /* §9.13 */
#define SYS_MFBAHR0   0xFFFFFE00u   /* §9.8, Table 22 */
#define SYS_MFBALR0   0xFFFFFE04u
#define SYS_MFBALR1   0xFFFFFE0Cu
#define SYS_MFBAHR2   0xFFFFFE10u
#define SYS_MFBALR2   0xFFFFFE14u
#define SYS_MFBAHR3   0xFFFFFE18u
#define SYS_MFBALR3   0xFFFFFE1Cu
#define SYS_GLBCTRL   0xFFFFFFDCu   /* §9.26 */
#define SYS_GCR_N     0xFFFFFFCCu   /* §9.24; SPNS004I Table 4 SYSTEM base */
#define SYS_SYSECR    0xFFFFFFE0u   /* §9.27 */
#define GLBCTRL_FLCONFIG (1u << 4)
#define MPUCTRL_OFF   0x20u         /* §9.2, MPU register offsets */
#define MFBALR_MS     (1u << 8)     /* §9.8.2 bit 8, memory-map select */

/* Block-size code for a fine memory select (SPNU189H Table 23): code n
 * selects 1K << (n - 1) bytes. Returns the smallest block >= bytes. */
static uint32_t f05_block_code(uint32_t bytes)
{
	uint32_t code = 1, size = 0x400;
	while (size < bytes && code < 15) {
		size <<= 1;
		code++;
	}
	return code;
}

static const char *f05_result_str(uint32_t rv)
{
	switch (rv) {
	case F05_R_OK:          return "OK";
	case F05_R_KEY_FAIL:    return "protection key match failed";
	case F05_R_BAD_OP:      return "unknown opcode";
	case F05_R_BAD_DESC:    return "bad descriptor or range";
	case F05_R_ERASE_FAIL:  return "erase failed (FMMSTAT.CSTAT)";
	case F05_R_PROG_FAIL:   return "program failed (FMMSTAT.CSTAT)";
	case F05_R_VERIFY_FAIL: return "verify mismatch";
	case F05_R_BLANK_FAIL:  return "not blank";
	case F05_R_DEPLETED:    return "validate sector failed: depleted bits";
	case F05_R_INVDAT:      return "invalid data: a 0 cannot be programmed to 1";
	case F05_R_SLOCK:       return "sector locked (FMMSTAT.SLOCK)";
	case F05_R_VDD3V:       return "3.3 V supply dipped during the operation";
	case F05_R_TIMEOUT:     return "flash module stayed busy";
	case F05_RESULT_UNRUN:  return "stub never ran (result untouched)";
	default:                return "unrecognised result code";
	}
}

struct tms470r1f05_bank {
	const struct f05_part *part;
	int first_global;   /* global index of this bank's first sector */
	int bank_idx;       /* FMMAC2.BANK value */
	bool probed;
};

/* ---------------------------------------------------------------- state */

struct f05_stub_ctx {
	struct target *target;
	bool inited;
	bool keys_allowed;          /* keys_allow opt-in, cleared after use */
	bool sram_used;             /* stub staged since the last release */
	bool wp_armed;              /* completion watchpoint set (kick only) */
	uint32_t keys[F05_KEY_WORDS];
	/* The keys stored in the part's FMPKEY row, which unlock it. All ones
	 * on a blank part; tracked across key writes and key-sector erases,
	 * and set by `unlock_keys` for a part that is already locked. They
	 * describe the flash, so a reset does not clear them. */
	uint32_t unlock[F05_KEY_WORDS];
	struct f05_stub_ctx *next;
};

static struct f05_stub_ctx *f05_ctx_list;

static struct f05_stub_ctx *f05_ctx_get(struct target *target)
{
	for (struct f05_stub_ctx *c = f05_ctx_list; c; c = c->next)
		if (c->target == target)
			return c;

	struct f05_stub_ctx *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->target = target;
	for (int i = 0; i < F05_KEY_WORDS; i++)
		c->unlock[i] = 0xFFFFFFFFu;
	c->next = f05_ctx_list;
	f05_ctx_list = c;
	return c;
}

/* ------------------------------------------------------------- helpers */

/* A register write on the target. Every call carries a citation
 * (docs/provenance.md; tests/lint_citations.py checks it). */
static int f05_wr32(struct target *t, uint32_t addr, uint32_t val)
{
	return target_write_u32(t, addr, val);
}

struct f05_kick {
	uint32_t op, addr, length, data_ptr;
	uint32_t flags, psa_mode, seed;
	struct f05_desc one;
	int timeout_ms;
	bool key_override;      /* use key_row/keys below, not part/ctx */
	uint32_t key_row, keys[4];
	/* out */
	uint32_t result, status[4], clamp_count, fmmstat;
};

static void f05_forget(struct target *target);
static int f05_stub_kick(struct target *target, const struct f05_part *part,
			 struct f05_kick *k);

/* Bulk SRAM write, read back and compared, so a write that went wrong is
 * caught before the stub uses it.
 *
 * Bench B2 (2026-12-06, junker): after roughly 800 or more JTAG
 * system-speed accesses without a resume (a JTAG read of 48 KB or more),
 * the next multi-word JTAG write never completed (SYSCOMP timeout) or
 * put its words at a stale base address, and the chip rebooted with no
 * SYSESR flag. Single-word accesses did not clear this; running the stub
 * (a PING) did, every time. The cause is not identified. So once the
 * stub is staged (part != NULL), each bulk write runs a PING first. The
 * stub image itself is written before any of that, from a fresh halt. */
static int f05_sram_write(struct target *t, const struct f05_part *part,
			  uint32_t addr, uint32_t len, const uint8_t *buf)
{
	uint8_t *back = malloc(len);
	if (!back)
		return ERROR_FAIL;
	int r = ERROR_FAIL;
	for (int attempt = 0; attempt < 2; attempt++) {
		if (part) {
			struct f05_kick k = { .op = F05_OP_PING, .timeout_ms = 5000 };
			r = f05_stub_kick(t, part, &k);
			if (r != ERROR_OK)
				break;
		}
		r = target_write_buffer(t, addr, len, buf);
		if (r == ERROR_OK)
			r = target_read_buffer(t, addr, len, back);
		if (r == ERROR_OK && memcmp(back, buf, len) == 0) {
			free(back);
			return ERROR_OK;
		}
		LOG_WARNING("tms470r1f05: SRAM write at 0x%08" PRIx32 " (%" PRIu32
			    " bytes) did not read back%s", addr, len,
			    attempt ? "" : "; retrying");
	}
	free(back);
	return r == ERROR_OK ? ERROR_FAIL : r;
}

/* A mailbox (SRAM) write. */
static int mb_wr(struct target *t, uint32_t addr, uint32_t val)
{
	return target_write_u32(t, addr, val);
}

static int f05_reg_write(struct target *t, const char *name, uint32_t val)
{
	struct reg *r = register_get_by_name(t->reg_cache, name, true);
	if (!r) {
		LOG_ERROR("tms470r1f05: no register named '%s' on %s",
			  name, target_name(t));
		return ERROR_FAIL;
	}
	uint8_t buf[8] = { 0 };
	buf_set_u32(buf, 0, 32, val);
	return r->type->set(r, buf);
}

static int f05_reg_read(struct target *t, const char *name, uint32_t *out)
{
	struct reg *r = register_get_by_name(t->reg_cache, name, true);
	if (!r)
		return ERROR_FAIL;
	if (!r->valid) {
		int rc = r->type->get(r);
		if (rc != ERROR_OK)
			return rc;
	}
	*out = buf_get_u32(r->value, 0, 32);
	return ERROR_OK;
}

/* OpenOCD's `sp` writes only the banked R13 of the mode the CPU is halted
 * in. Every bank is set, so the stub has a stack whatever mode it ends up
 * in. */
static int f05_set_all_banked_sps(struct target *t, uint32_t sp)
{
	static const char * const banks[] = {
		"sp_usr", "sp_svc", "sp_abt", "sp_und", "sp_irq", "sp_fiq",
	};
	int r = ERROR_OK;
	for (size_t i = 0; i < ARRAY_SIZE(banks); i++) {
		int rc = f05_reg_write(t, banks[i], sp);
		if (rc != ERROR_OK)
			r = rc;
	}
	return r;
}

/* The stub writes `magic` last; a write watchpoint on it halts the core
 * the moment the op is done. EmbeddedICE comparators fire only on CPU
 * writes, so the JTAG write that clears `magic` before a kick does not
 * trip it. */
/* Armed only for the length of one kick. Bench B2 (2026-12-06, junker):
 * left armed between kicks, a long JTAG read made the next multi-word
 * JTAG write use the watched address (mailbox.magic) as its base, so
 * staged data landed over the mailbox and the stub read garbage
 * descriptors (an illegal-address reset). */
static int f05_wp_arm(struct target *t, struct f05_stub_ctx *ctx)
{
	if (ctx->wp_armed)
		return ERROR_OK;
	int r = watchpoint_add(t, MB(magic), 4, WPT_WRITE, 0, 0xffffffff);
	if (r == ERROR_OK)
		ctx->wp_armed = true;
	return r;
}

static void f05_wp_disarm(struct target *t, struct f05_stub_ctx *ctx)
{
	if (!ctx || !ctx->wp_armed)
		return;
	watchpoint_remove(t, MB(magic));
	ctx->wp_armed = false;
}

static int f05_halt(struct target *t)
{
	if (t->state == TARGET_HALTED)
		return ERROR_OK;
	int r = target_halt(t);
	if (r != ERROR_OK)
		return r;
	return target_wait_state(t, TARGET_HALTED, 1000);
}

/* --------------------------------------------------------- chip bring-up */

/* Feed the analog watchdog with the documented key sequence. The two
 * dies of a dual-die package share /RESET, so this runs on every declared
 * target. Any other value written to WKEY resets the device. */
static int f05_wdog_feed(struct target *t)
{
	int r;
	/* SPNU189H §5.4, §9.13 Table 27: 0xE5 ... */
	r  = f05_wr32(t, SYS_WKEY, 0xE5);
	/* SPNU189H §9.13: ... then 0xA3 discharges the watchdog. */
	r |= f05_wr32(t, SYS_WKEY, 0xA3);
	return r;
}

/* Map flash at 0 and 32 KB of SRAM at 0x00200000, and open the RAM to
 * the CPU. Only the selects the stub needs are touched: selects 0 and 1
 * (flash; select 1 is disabled so select 0 alone covers the part) and
 * selects 2 and 3 (the two RAM selects of every part in the table).
 * Clocks are left as they are; the CSM is used as reset configures it
 * (bench B2-03). */
static int f05_setup_chip(struct target *t, const struct f05_part *part)
{
	int r = ERROR_OK;
	uint32_t flash_code = f05_block_code(f05_flash_size(part));

	/* SPNU189H §3.3.2, §9.2.1: MPUCTRL = 0 disables all four MPU
	 * channels, leaving only block protection on the RAM. */
	r |= f05_wr32(t, part->mpu_base + MPUCTRL_OFF, 0);

	/* SPNU189H §9.8.3 (MFBAHRx = address bits 31:16). RAM select 2 at
	 * 0x00200000; SPNA091A App. A.3 shows the same encoding. */
	r |= f05_wr32(t, SYS_MFBAHR2, F05_SRAM_LO >> 16);
	/* SPNU189H §9.8.4, Table 23: block size 0110 = 32K, a multiple of
	 * which the base is (§3.2.1 note); RONLY = PRIV = AW = 0. */
	r |= f05_wr32(t, SYS_MFBALR2, (F05_SRAM_LO & 0xFC00u) | (0x6u << 4));
	/* SPNU189H Table 23: block size 0000 disables RAM select 3. The two
	 * RAM selects must not sit a block-size multiple apart (SPNS004I
	 * Table 2 note), and the stub needs only one. */
	r |= f05_wr32(t, SYS_MFBALR3, 0);
	/* SPNS004I Table 2: flash is on memory selects 0 and 1. Firmware
	 * may leave select 1 decoding part of the range select 0 is about
	 * to cover; an overlap resets the chip on access (SPNU189H §9.28
	 * ILLMAP, bench B1-09). Block size 0000 disables it (Table 23),
	 * before select 0 grows. */
	r |= f05_wr32(t, SYS_MFBALR1, 0);
	/* SPNU189H §9.8.1: flash select 0 at address 0. */
	r |= f05_wr32(t, SYS_MFBAHR0, 0);
	/* SPNU189H §9.8.2, Table 23: block size covering the part's flash,
	 * then MS (bit 8) set last to enable the map (§3.2.2). */
	r |= f05_wr32(t, SYS_MFBALR0, (flash_code << 4) | MFBALR_MS);

	return r == ERROR_OK ? ERROR_OK : ERROR_FAIL;
}

static int f05_stub_ensure(struct target *target, const struct f05_part *part)
{
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	if (!ctx)
		return ERROR_FAIL;
	if (ctx->inited)
		return ERROR_OK;

	int r = f05_halt(target);
	if (r != ERROR_OK)
		return r;

	/* Every declared target: a dual-die package shares /RESET. */
	for (struct target *t = all_targets; t; t = t->next) {
		if (f05_halt(t) == ERROR_OK)
			f05_wdog_feed(t);
	}

	/* Command writes need standard read mode, typically up to 24 MHz
	 * (SPNU213B §3.2.1, §4.3 note; SPNA091A §3.3). SYSCLK cannot be
	 * derived from the public documents (GLBCTRL's PLL fields are
	 * described in a separate PLL guide), so GLBCTRL is logged for the
	 * bench record. f05_clock_slow() divides SYSCLK around each stub
	 * run on parts where the bench found the divider. */
	uint32_t glb = 0;
	if (target_read_u32(target, SYS_GLBCTRL, &glb) == ERROR_OK)
		LOG_INFO("tms470r1f05: %s: GLBCTRL 0x%08" PRIx32 " (flash commands "
			 "need SYSCLK within standard read mode, typically <= 24 MHz)",
			 target_name(target), glb);

	r = f05_setup_chip(target, part);
	if (r != ERROR_OK) {
		LOG_ERROR("tms470r1f05: memory-select setup failed on %s",
			  target_name(target));
		return r;
	}

	/* Read back inside f05_sram_write: also catches a RAM that is not
	 * where the selects say. */
	r = f05_sram_write(target, NULL, F05_STUB_LOAD, F05_STUB_IMAGE_LEN,
			   f05_stub_image);
	if (r != ERROR_OK) {
		LOG_ERROR("tms470r1f05: failed to stage the stub at 0x%08X; is "
			  "RAM mapped there?", F05_STUB_LOAD);
		return r;
	}

	/* CPSR 0xDF: ARM state, IRQ and FIQ masked, System mode (privileged,
	 * as the system registers require, SPNU189H §9.26 "WP"). */
	r  = f05_reg_write(target, "cpsr", 0xDF);
	r |= f05_set_all_banked_sps(target, F05_STACK_TOP);
	if (r != ERROR_OK)
		return ERROR_FAIL;

	ctx->inited = true;
	ctx->sram_used = true;
	LOG_INFO("tms470r1f05: stub staged on %s (%d bytes at 0x%08X, entry 0x%08X, ABI %u)",
		 target_name(target), F05_STUB_IMAGE_LEN,
		 F05_STUB_LOAD, F05_STUB_ENTRY, F05_ABI_VERSION);
	return ERROR_OK;
}

/* ------------------------------------------------------------- the kick */


/* Flash commands and configuration mode need SYSCLK within standard read
 * mode, typically 24 MHz or less (SPNU213B §3.2.1; SPNS004I f(CONFIG)).
 * On parts with gcr_n_div, divide by at least 4 for the duration of a
 * stub run. The undivided clock is M x f(OSC), at most 8 x 10 MHz
 * (SPNS004I), so this gives at most 20 MHz; the bench units' 60 MHz
 * gives 15 MHz. Returns true and the old value if GCR_N was changed. */
static bool f05_clock_slow(struct target *t, const struct f05_part *part,
			   uint32_t *saved)
{
	static bool warned;
	uint32_t g;

	if (!part->gcr_n_div) {
		if (!warned)
			LOG_WARNING("tms470r1f05: %s: SYSCLK is not managed on "
				    "this part; flash commands need it at "
				    "24 MHz or less", part->name);
		warned = true;
		return false;
	}
	if (target_read_u32(t, SYS_GCR_N, &g) != ERROR_OK)
		return false;
	g &= 0xFFFFu;
	if ((g & 3u) >= 2u)
		return false;           /* already divided by 4 or more */
	/* bench B1-10: GCR_N[1:0] = 10 divides SYSCLK by 4. */
	if (f05_wr32(t, SYS_GCR_N, (g & ~3u) | 2u) != ERROR_OK)
		return false;
	*saved = g;
	return true;
}

static void f05_clock_restore(struct target *t, uint32_t saved)
{
	/* bench B1-10: the divider the firmware had, restored last. */
	f05_wr32(t, SYS_GCR_N, saved);
}

static int f05_stub_kick_raw(struct target *target, const struct f05_part *part,
			     struct f05_kick *k);

/* Run one op with SYSCLK lowered (see f05_clock_slow). The stub leaves
 * the flash registers as it found them (pipeline included) before the
 * clock goes back up. Not restored if the chip reset during the op: the
 * firmware has set its own clock by then. */
static int f05_stub_kick(struct target *target, const struct f05_part *part,
			 struct f05_kick *k)
{
	int r = f05_stub_ensure(target, part);
	if (r != ERROR_OK)
		return r;
	uint32_t saved = 0;
	bool slowed = f05_clock_slow(target, part, &saved);
	r = f05_stub_kick_raw(target, part, k);
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	if (slowed && ctx && ctx->inited)
		f05_clock_restore(target, saved);
	return r;
}

static int f05_stub_kick_raw(struct target *target, const struct f05_part *part,
			     struct f05_kick *k)
{
	int r = f05_stub_ensure(target, part);
	if (r != ERROR_OK)
		return r;

	/* The mailbox keys unlock the part: the stub matches them against the
	 * key row now in flash (SPNU213B §3.4.2), so they are the part's
	 * stored keys (ctx->unlock). The keys_allow words are the keys an
	 * image is about to write, not the keys in the part, and are never
	 * used to unlock: doing so failed every write after an opt-in (bench
	 * B3-06). */
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	uint32_t keys[F05_KEY_WORDS];
	for (int i = 0; i < F05_KEY_WORDS; i++)
		keys[i] = k->key_override ? k->keys[i] : ctx->unlock[i];

	r  = mb_wr(target, MB(op), k->op);
	r |= mb_wr(target, MB(addr), k->addr);
	r |= mb_wr(target, MB(length), k->length);
	r |= mb_wr(target, MB(data_ptr), k->data_ptr);
	r |= mb_wr(target, MB(result), F05_RESULT_UNRUN);
	for (int i = 0; i < 4; i++)
		r |= mb_wr(target, MB(status[0]) + 4u * i, 0);
	r |= mb_wr(target, MB(magic), 0);
	r |= mb_wr(target, MB(abi_version), 0);
	r |= mb_wr(target, MB(flags), k->flags);
	r |= mb_wr(target, MB(psa_mode), k->psa_mode);
	r |= mb_wr(target, MB(seed), k->seed);
	r |= mb_wr(target, MB(clamp_count), 0);
	r |= mb_wr(target, MB(fmmstat), 0);
	r |= mb_wr(target, MB(one.addr), k->one.addr);
	r |= mb_wr(target, MB(one.len), k->one.len);
	r |= mb_wr(target, MB(one.bank), k->one.bank);
	r |= mb_wr(target, MB(one.bse), k->one.bse);
	for (int g = 0; g < 2; g++) {
		r |= mb_wr(target, MB(guard[0][0]) + 8u * g, part->guard[g][0]);
		r |= mb_wr(target, MB(guard[0][1]) + 8u * g, part->guard[g][1]);
	}
	r |= mb_wr(target, MB(fm_base), part->fm_base);
	r |= mb_wr(target, MB(key_row), k->key_override ? k->key_row : part->key_row);
	for (int i = 0; i < F05_KEY_WORDS; i++)
		r |= mb_wr(target, MB(keys[0]) + 4u * i, keys[i]);
	if (r != ERROR_OK)
		return ERROR_FAIL;

	/* The stub parks at stub_done after each op, so PC is set on every
	 * kick. CPSR too: the stub's own MSR to System mode (start.asm)
	 * needs a privileged mode to start from, and the firmware may run in
	 * User mode. start.asm sets SP itself (bench B2: SP written through
	 * the register cache landed in the wrong bank after a Supervisor-mode
	 * halt, and an SP carried across kicks sank 24 bytes per op). */
	r = f05_reg_write(target, "cpsr", 0xDF);
	if (r != ERROR_OK)
		return r;
	r = f05_reg_write(target, "pc", F05_STUB_ENTRY);
	if (r != ERROR_OK)
		return r;

	r = f05_wp_arm(target, ctx);
	if (r != ERROR_OK)
		return r;

	r = target_resume(target, 0, F05_STUB_ENTRY, 1, 0);
	if (r != ERROR_OK) {
		f05_wp_disarm(target, ctx);
		return r;
	}

	r = target_wait_state(target, TARGET_HALTED, k->timeout_ms);
	if (r != ERROR_OK) {
		LOG_ERROR("tms470r1f05: op %" PRIu32 " timed out after %d ms",
			  k->op, k->timeout_ms);
		target_halt(target);
		target_wait_state(target, TARGET_HALTED, 1000);
		f05_wp_disarm(target, ctx);
		ctx->inited = false;   /* state may be torn */
		return ERROR_FLASH_OPERATION_FAILED;
	}
	f05_wp_disarm(target, ctx);

	uint32_t magic = 0, abi = 0;
	target_read_u32(target, MB(magic), &magic);
	target_read_u32(target, MB(abi_version), &abi);
	target_read_u32(target, MB(result), &k->result);
	for (int i = 0; i < 4; i++)
		target_read_u32(target, MB(status[0]) + 4u * i, &k->status[i]);
	target_read_u32(target, MB(clamp_count), &k->clamp_count);
	target_read_u32(target, MB(fmmstat), &k->fmmstat);

	if (magic != F05_MAGIC_DONE) {
		uint32_t pc = 0;
		f05_reg_read(target, "pc", &pc);
		LOG_ERROR("tms470r1f05: op %" PRIu32 " did not complete "
			  "(magic 0x%08" PRIx32 ", pc 0x%08" PRIx32 ")",
			  k->op, magic, pc);
		if (pc < F05_SRAM_LO || pc >= F05_SRAM_HI) {
			LOG_ERROR("tms470r1f05: pc outside the stub region; "
				  "the chip probably reset. Re-initialising.");
			f05_forget(target);   /* and drop a keys_allow opt-in */
		}
		return ERROR_FLASH_OPERATION_FAILED;
	}

	if (abi != F05_ABI_VERSION) {
		LOG_ERROR("tms470r1f05: stub reports ABI version %" PRIu32
			  ", this driver speaks version %u",
			  abi, F05_ABI_VERSION);
		ctx->inited = false;
		return ERROR_FAIL;
	}

	if (k->clamp_count)
		LOG_WARNING("tms470r1f05: %" PRIu32 " word(s) in protection-key "
			    "rows were written as 0xFFFFFFFF instead of the "
			    "image's values (see 'tms470r1f05 keys_allow')",
			    k->clamp_count);

	if (k->result != F05_R_OK) {
		LOG_ERROR("tms470r1f05: op %" PRIu32 " failed: %s (0x%08" PRIx32
			  "); status 0x%08" PRIx32 " 0x%08" PRIx32 " 0x%08" PRIx32
			  ", FMMSTAT 0x%04" PRIx32,
			  k->op, f05_result_str(k->result), k->result,
			  k->status[0], k->status[1], k->status[2], k->fmmstat);
		return ERROR_FLASH_OPERATION_FAILED;
	}
	return ERROR_OK;
}

/* ------------------------------------------------- reset event + teardown */

static void f05_forget(struct target *target)
{
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	if (ctx) {
		ctx->inited = false;
		ctx->keys_allowed = false;   /* the opt-in does not survive reset */
	}
}

/* A stale watchpoint survives a soft reset and halts the firmware's own
 * SRAM writes, and the ARM7TDMI has only two comparators. */
static int f05_teardown(struct target *target)
{
	f05_wp_disarm(target, f05_ctx_get(target));
	f05_forget(target);
	return ERROR_OK;
}

/* Hand the chip back to its firmware. Once the stub is staged the
 * firmware's RAM (data and stack) is overwritten, so it cannot simply be
 * resumed; and a core released from debug state at an arbitrary PC ran on
 * through SRAM executing mailbox and staging data (bench B2, 2026-12-06),
 * which left the next session's first op to hit an illegal-address reset.
 * A software reset (SPNU189H §9.27: SYSECR.15:14 = 00 resets) boots the
 * firmware cleanly. It is issued by the core running normally from SRAM,
 * not as a JTAG write: a reset taken during a debug-state access left the
 * debug logic asserting a halt, and the firmware stopped within its first
 * instructions on every later boot (bench B2). Does nothing if the stub
 * was not staged. */
static int f05_release(struct target *target, struct command_invocation *cmd)
{
	/* ARM: MVN r0,#0x1F (r0 = 0xFFFFFFE0, SYSECR); MOV r1,#0;
	 * STR r1,[r0]; B .  The store is the MMIO write: SPNU189H §9.27,
	 * SYSECR.15:14 = 00 is a global system reset. */
	static const uint32_t code[4] = {
		0xE3E0001Fu, 0xE3A01000u, 0xE5801000u, 0xEAFFFFFEu,
	};
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	if (!ctx || !ctx->sram_used) {
		command_print(cmd, "release %s: stub not staged; target left as is",
			      target_name(target));
		return ERROR_OK;
	}
	int r = f05_halt(target);
	if (r != ERROR_OK)
		return r;
	f05_teardown(target);

	uint8_t buf[sizeof(code)];
	for (unsigned int i = 0; i < ARRAY_SIZE(code); i++)
		target_buffer_set_u32(target, buf + 4 * i, code[i]);
	r = f05_sram_write(target, NULL, F05_STAGING, sizeof(buf), buf);
	if (r == ERROR_OK)
		r = f05_reg_write(target, "cpsr", 0xDF);  /* SYSECR is WP */
	if (r == ERROR_OK)
		r = f05_reg_write(target, "pc", F05_STAGING);
	if (r == ERROR_OK)
		r = target_resume(target, 0, F05_STAGING, 1, 0);
	if (r != ERROR_OK) {
		command_print(cmd, "release %s: could not run the reset; reset "
			      "or power-cycle the board", target_name(target));
		return r;
	}
	ctx->sram_used = false;
	command_print(cmd, "release %s: software reset (SYSECR), firmware "
		      "restarts", target_name(target));
	return ERROR_OK;
}

static int f05_reset_handler(struct target *target, enum target_event event,
			     void *priv)
{
	if (event == TARGET_EVENT_RESET_END)
		f05_forget(target);
	return ERROR_OK;
}

static void f05_register_reset_handler(struct target *target)
{
	/* OpenOCD refuses a duplicate (callback, priv) pair, so this is safe
	 * to call from every bank declaration. */
	target_register_event_callback(f05_reset_handler, target);
}

/* flash bank <name> tms470r1f05 <base> <size> 0 0 <target> [part] */
FLASH_BANK_COMMAND_HANDLER(tms470r1f05_flash_bank_command)
{
	if (CMD_ARGC < 6)
		return ERROR_COMMAND_SYNTAX_ERROR;

	const struct f05_part *part = f05_part_default();
	if (CMD_ARGC > 6) {
		part = f05_part_by_name(CMD_ARGV[6]);
		if (!part) {
			LOG_ERROR("tms470r1f05: unknown part '%s'; known parts:",
				  CMD_ARGV[6]);
			for (unsigned int i = 0; i < f05_n_parts; i++)
				LOG_ERROR("  %s%s", f05_parts[i].name,
					  f05_parts[i].validated ? "" : " (untested)");
			return ERROR_FLASH_BANK_INVALID;
		}
	}

	int first = f05_bank_first_sector(part, (uint32_t)bank->base);
	if (first < 0) {
		LOG_ERROR("tms470r1f05: base 0x%08" TARGET_PRIxADDR " is not a bank "
			  "base of %s", bank->base, part->name);
		return ERROR_FLASH_BANK_INVALID;
	}

	struct tms470r1f05_bank *priv = calloc(1, sizeof(*priv));
	if (!priv)
		return ERROR_FAIL;
	priv->part = part;
	priv->first_global = first;
	priv->bank_idx = part->sectors[first].bank;
	priv->probed = false;
	bank->driver_priv = priv;

	if (!part->validated)
		LOG_WARNING("tms470r1f05: %s should work but has not been "
			    "bench-validated; please report results", part->name);

	f05_register_reset_handler(bank->target);
	return ERROR_OK;
}

static int tms470r1f05_probe(struct flash_bank *bank)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;
	struct target *target = bank->target;

	int r = f05_halt(target);
	if (r != ERROR_OK)
		return r;

	/* Device identification register (SPNU189H §9). Logged only: the
	 * sector map comes from the declared part, not from this. */
	uint32_t ident = 0;
	if (target_read_u32(target, 0xFFFFFFF0, &ident) == ERROR_OK)
		LOG_INFO("tms470r1f05: %s: device ident 0x%08" PRIx32,
			 target_name(target), ident);

	int n = f05_bank_num_sectors(part, (uint32_t)bank->base);
	if (n < 0)
		return ERROR_FLASH_BANK_INVALID;

	free(bank->sectors);
	bank->sectors = calloc((size_t)n, sizeof(struct flash_sector));
	if (!bank->sectors)
		return ERROR_FAIL;
	bank->num_sectors = (unsigned int)n;

	for (int i = 0; i < n; i++) {
		const struct f05_sector *sec = &part->sectors[priv->first_global + i];
		bank->sectors[i].offset       = sec->base - (uint32_t)bank->base;
		bank->sectors[i].size         = sec->len;
		bank->sectors[i].is_erased    = -1;
		bank->sectors[i].is_protected = 0;
	}

	priv->probed = true;
	return ERROR_OK;
}

static int tms470r1f05_auto_probe(struct flash_bank *bank)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	if (priv->probed)
		return ERROR_OK;
	return tms470r1f05_probe(bank);
}

/* There is no persistent protection register: sector enables are opened
 * per operation by the stub. These flags are a software lock only. */
static int tms470r1f05_protect(struct flash_bank *bank, int set,
			       unsigned int first, unsigned int last)
{
	if (last >= bank->num_sectors || first > last)
		return ERROR_COMMAND_ARGUMENT_INVALID;
	for (unsigned int i = first; i <= last; i++)
		bank->sectors[i].is_protected = set ? 1 : 0;
	return ERROR_OK;
}

static int tms470r1f05_protect_check(struct flash_bank *bank)
{
	return ERROR_OK;
}

static int tms470r1f05_erase(struct flash_bank *bank, unsigned int first,
			     unsigned int last)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);

	if (last >= bank->num_sectors || first > last)
		return ERROR_COMMAND_ARGUMENT_INVALID;

	unsigned int n = last - first + 1;
	if (16u * n > F05_STAGING_SIZE)
		return ERROR_COMMAND_ARGUMENT_INVALID;

	uint8_t *descs = malloc(16u * n);
	if (!descs)
		return ERROR_FAIL;
	for (unsigned int i = first; i <= last; i++) {
		if (bank->sectors[i].is_protected == 1) {
			LOG_ERROR("tms470r1f05: sector %u is protected", i);
			free(descs);
			return ERROR_FLASH_PROTECTED;
		}
		int g = priv->first_global + (int)i;
		struct f05_sector_desc d;
		f05_desc_for_sector(part, g, &d);
		if (ctx && ctx->keys_allowed && f05_keys_overlap(part, d.addr, d.len))
			LOG_INFO("tms470r1f05: sector %d holds a key row; the "
				 "following write will be checked against the "
				 "keys_allow words", g);
		uint8_t *p = descs + 16u * (i - first);
		target_buffer_set_u32(bank->target, p + 0, d.addr);
		target_buffer_set_u32(bank->target, p + 4, d.len);
		target_buffer_set_u32(bank->target, p + 8, d.bank);
		target_buffer_set_u32(bank->target, p + 12, d.bse);
	}

	int r = f05_stub_ensure(bank->target, part);
	if (r == ERROR_OK)
		r = f05_sram_write(bank->target, part, F05_STAGING, 16u * n, descs);
	free(descs);
	if (r != ERROR_OK)
		return r;

	LOG_INFO("tms470r1f05: erasing global sectors %d..%d",
		 priv->first_global + (int)first, priv->first_global + (int)last);

	/* An erase can take seconds per sector (SPNS004I flash timings). */
	struct f05_kick k = {
		.op = F05_OP_ERASE_BATCH, .length = n, .data_ptr = F05_STAGING,
		.timeout_ms = 20000 * (int)n,
	};
	r = f05_stub_kick(bank->target, part, &k);

	/* An erased key sector leaves the key row blank, so the part unlocks
	 * with all ones again. A batch stops at descriptor status[2]. */
	uint32_t done = (r == ERROR_OK) ? n :
		(k.result != F05_RESULT_UNRUN ? k.status[2] : 0);
	for (unsigned int i = first; i < first + done && i <= last; i++) {
		const struct f05_sector *sec =
			&part->sectors[priv->first_global + (int)i];
		if (ctx && part->key_row >= sec->base &&
		    part->key_row < sec->base + sec->len) {
			for (int w = 0; w < F05_KEY_WORDS; w++)
				ctx->unlock[w] = 0xFFFFFFFFu;
			LOG_INFO("tms470r1f05: key sector erased; the part now "
				 "unlocks with blank keys");
		}
	}

	if (r != ERROR_OK) {
		if (k.result != F05_RESULT_UNRUN)
			LOG_ERROR("tms470r1f05: erase stopped at descriptor %" PRIu32
				  " (global sector %d)", k.status[2],
				  priv->first_global + (int)first + (int)k.status[2]);
		return r;
	}

	for (unsigned int i = first; i <= last; i++)
		bank->sectors[i].is_erased = 1;
	return ERROR_OK;
}

/* Mark every sector the device range [dev_start, dev_end) touches. */
static void f05_mark_written(struct flash_bank *bank, uint32_t dev_start,
			     uint32_t dev_end)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	for (unsigned int i = 0; i < bank->num_sectors; i++) {
		const struct f05_sector *sec =
			&priv->part->sectors[priv->first_global + (int)i];
		if (dev_start < sec->base + sec->len && dev_end > sec->base)
			bank->sectors[i].is_erased = 0;
	}
}

/* Sector enables (BSE bits) for every sector of `bank_idx` that
 * [addr, addr+len) touches. */
static uint32_t f05_bse_for_range(const struct f05_part *part, int bank_idx,
				  uint32_t addr, uint32_t len)
{
	uint32_t bse = 0;
	for (unsigned int i = 0; i < part->n_sectors; i++) {
		const struct f05_sector *s = &part->sectors[i];
		if (s->bank == bank_idx && addr < s->base + s->len &&
		    addr + len > s->base)
			bse |= 1u << s->idx_in_bank;
	}
	return bse;
}

/* Widen the caller's buffer to the plan's word-aligned extent, filling
 * the pad bytes by pre-reading them from flash so they survive the
 * program. Returns a malloc'd buffer the caller frees, or NULL. */
static uint8_t *f05_widen(struct flash_bank *bank,
			  const struct f05_write_plan *plan,
			  const uint8_t *buffer, uint32_t offset, uint32_t count,
			  uint32_t *total_out)
{
	uint32_t total = plan->head_pad + count + plan->tail_pad;
	uint8_t *wide = malloc(total);
	if (!wide)
		return NULL;

	uint32_t start = (uint32_t)bank->base + offset - plan->head_pad;

	if (plan->head_pad &&
	    target_read_buffer(bank->target, start, plan->head_pad, wide)
		!= ERROR_OK) {
		free(wide);
		return NULL;
	}
	if (plan->tail_pad &&
	    target_read_buffer(bank->target, start + plan->head_pad + count,
			       plan->tail_pad, wide + plan->head_pad + count)
		!= ERROR_OK) {
		free(wide);
		return NULL;
	}
	memcpy(wide + plan->head_pad, buffer, count);
	*total_out = total;
	return wide;
}

/* After a PROGRAM kick that may have written the FMPKEY row with the
 * keys_allow flag: flash bits only go from 1 to 0, so the stored keys
 * become the old keys ANDed with the words written. `data` is the chunk
 * as staged (big-endian words at k->addr). */
static void f05_track_key_write(struct target *target,
				const struct f05_part *part,
				const struct f05_kick *k, const uint8_t *data,
				int result)
{
	struct f05_stub_ctx *ctx = f05_ctx_get(target);
	if (!ctx || k->op != F05_OP_PROGRAM || !(k->flags & F05_F_KEYS_ALLOW))
		return;
	uint32_t row = part->key_row;
	if (!(row < k->addr + k->length && row + 4u * F05_KEY_WORDS > k->addr))
		return;
	if (result != ERROR_OK) {
		LOG_WARNING("tms470r1f05: a write over the key row at 0x%08" PRIx32
			    " failed; the stored keys are unknown. Check with "
			    "'tms470r1f05 keymatch' and set 'unlock_keys'", row);
		return;
	}
	for (int i = 0; i < F05_KEY_WORDS; i++) {
		uint32_t a = row + 4u * (uint32_t)i;
		if (a >= k->addr && a < k->addr + k->length)
			ctx->unlock[i] &= target_buffer_get_u32(target,
							       data + (a - k->addr));
	}
	LOG_WARNING("tms470r1f05: key row written; the part now unlocks with "
		    "%08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
		    ". Record these keys.", ctx->unlock[0], ctx->unlock[1],
		    ctx->unlock[2], ctx->unlock[3]);
}

/* Stage each chunk in SRAM and kick `op` (PROGRAM or VERIFY) on it.
 *
 * OFFSET CONVENTION: OpenOCD passes an offset relative to bank->base,
 * while f05_plan_write() works in device addresses. The conversion
 * happens exactly once, here; chunk flash_offset values are then device
 * addresses and go to the stub as they are. */
static int f05_stage_and_kick(struct flash_bank *bank, uint32_t op,
			      uint32_t flags, const uint8_t *buffer,
			      uint32_t offset, uint32_t count,
			      uint32_t *dev_start_out, uint32_t *dev_end_out)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;
	struct f05_write_plan plan;

	if (f05_plan_write(part, (uint32_t)bank->base + offset, count, &plan) != 0)
		return ERROR_FLASH_DST_OUT_OF_BANK;

	uint32_t total = count;
	uint8_t *wide = NULL;
	const uint8_t *src = buffer;

	if (plan.head_pad || plan.tail_pad) {
		wide = f05_widen(bank, &plan, buffer, offset, count, &total);
		if (!wide)
			return ERROR_FAIL;
		src = wide;
	}

	int r = f05_stub_ensure(bank->target, part);
	uint32_t consumed = 0;
	for (int i = 0; r == ERROR_OK && i < plan.nchunks; i++) {
		const struct f05_chunk *c = &plan.chunks[i];
		int sec = f05_sector_of_offset(part, c->flash_offset);
		int bidx = part->sectors[sec].bank;

		r = f05_sram_write(bank->target, part, c->buf_addr, c->len,
				   src + consumed);
		if (r != ERROR_OK)
			break;

		struct f05_kick k = {
			.op = op, .addr = c->flash_offset, .length = c->len,
			.data_ptr = c->buf_addr, .flags = flags,
			.one = { c->flash_offset, c->len, (uint32_t)bidx,
				 f05_bse_for_range(part, bidx, c->flash_offset, c->len) },
			.timeout_ms = 30000,
		};
		r = f05_stub_kick(bank->target, part, &k);
		f05_track_key_write(bank->target, part, &k, src + consumed, r);
		consumed += c->len;
	}

	if (dev_start_out)
		*dev_start_out = plan.chunks[0].flash_offset;
	if (dev_end_out)
		*dev_end_out = plan.chunks[plan.nchunks - 1].flash_offset +
			       plan.chunks[plan.nchunks - 1].len;

	free(wide);
	return r;
}

/* The key-row policy (tms470r1f05_keys.h) for a write. Returns ERROR_OK
 * and sets *flags, or ERROR_FAIL if the write must be refused. */
static int f05_key_policy(struct flash_bank *bank, const uint8_t *buffer,
			  uint32_t offset, uint32_t count, uint32_t *flags)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);
	uint32_t dev = (uint32_t)bank->base + offset;

	*flags = 0;
	if (!f05_keys_overlap(part, dev, count))
		return ERROR_OK;

	bool any_ok_keys = false;
	for (int g = 0; g < F05_MAX_GUARDS; g++) {
		uint32_t img[F05_KEY_WORDS];
		uint32_t gb = part->guard[g][0], gl = part->guard[g][1];
		/* Only the guard rows this write touches. */
		if (!gl || !(dev < gb + gl && dev + count > gb))
			continue;
		if (f05_keys_from_image(part, g, buffer, dev, count, img) != 0)
			continue;
		const uint32_t *allowed = (ctx && ctx->keys_allowed) ? ctx->keys : NULL;
		switch (f05_keys_check(allowed, img)) {
		case F05_KEYS_REFUSE:
			LOG_ERROR("tms470r1f05: the image's words at 0x%08" PRIx32
				  " (%08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
				  ") differ from the keys_allow words; refusing to "
				  "write", part->guard[g][0], img[0], img[1], img[2], img[3]);
			return ERROR_FAIL;
		case F05_KEYS_CLAMP:
			LOG_WARNING("tms470r1f05: the image sets non-blank words in "
				    "the key row at 0x%08" PRIx32 "; they will be "
				    "written as 0xFFFFFFFF", part->guard[g][0]);
			break;
		case F05_KEYS_OK:
			if (allowed)
				any_ok_keys = true;
			break;
		}
	}
	/* With keys_allow set, every touched row is OK or the write was
	 * refused above, so lifting the clamp for the whole write is safe. */
	if (any_ok_keys)
		*flags |= F05_F_KEYS_ALLOW;
	return ERROR_OK;
}

static int tms470r1f05_write(struct flash_bank *bank, const uint8_t *buffer,
			     uint32_t offset, uint32_t count)
{
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);
	uint32_t flags = 0, dev_start = 0, dev_end = 0;

	int r = f05_key_policy(bank, buffer, offset, count, &flags);
	if (r == ERROR_OK)
		r = f05_stage_and_kick(bank, F05_OP_PROGRAM, flags, buffer, offset,
				       count, &dev_start, &dev_end);
	if (ctx)
		ctx->keys_allowed = false;   /* the opt-in covers one write */
	if (r != ERROR_OK)
		return r;

	f05_mark_written(bank, dev_start, dev_end);

	/* A blank reset vector after writing device address 0 will not boot. */
	if (bank->base + offset == 0 && count >= 4 &&
	    buffer[0] == 0xFF && buffer[1] == 0xFF &&
	    buffer[2] == 0xFF && buffer[3] == 0xFF)
		LOG_WARNING("tms470r1f05: the reset vector at 0x0 is blank "
			    "(0xFFFFFFFF); the part will not boot this image");
	return ERROR_OK;
}

/* Runs the comparison on-chip, so the image never comes back over JTAG. */
static int tms470r1f05_verify(struct flash_bank *bank, const uint8_t *buffer,
			      uint32_t offset, uint32_t count)
{
	return f05_stage_and_kick(bank, F05_OP_VERIFY, 0, buffer, offset, count,
				  NULL, NULL);
}

static int tms470r1f05_erase_check(struct flash_bank *bank)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;

	for (unsigned int i = 0; i < bank->num_sectors; i++) {
		const struct f05_sector *sec = &part->sectors[priv->first_global + (int)i];
		struct f05_kick k = {
			.op = F05_OP_BLANK, .addr = sec->base, .length = sec->len,
			.timeout_ms = 30000,
		};
		int r = f05_stub_kick(bank->target, part, &k);
		if (r == ERROR_OK) {
			bank->sectors[i].is_erased = 1;
		} else if (k.result == F05_R_BLANK_FAIL) {
			bank->sectors[i].is_erased = 0;
		} else {
			bank->sectors[i].is_erased = -1;
			return r;
		}
	}
	return ERROR_OK;
}

static int tms470r1f05_info(struct flash_bank *bank,
			    struct command_invocation *cmd)
{
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;

	command_print_sameline(cmd, "%s F05 (%s), bank %d, global sectors %d..%d\n",
			       part->name, part->validated ? "validated" : "untested",
			       priv->bank_idx, priv->first_global,
			       priv->first_global + (int)bank->num_sectors - 1);

	for (unsigned int i = 0; i < bank->num_sectors; i++)
		command_print_sameline(cmd,
			"  sector %2u (global %2d): offset 0x%05" PRIx32
			", size 0x%05" PRIx32 "%s\n",
			i, priv->first_global + (int)i,
			bank->sectors[i].offset, bank->sectors[i].size,
			bank->sectors[i].is_protected == 1 ? ", locked (software)" : "");
	return ERROR_OK;
}

/* ------------------------------------------------------------- commands */

/* Every chip-side command names a flash bank, like the rest of OpenOCD. */
static int f05_bank_arg(struct command_invocation *cmd, const char *arg,
			struct flash_bank **bank_out)
{
	unsigned int num;
	COMMAND_PARSE_NUMBER(uint, arg, num);
	int r = get_flash_bank_by_num(num, bank_out);
	if (r != ERROR_OK)
		return r;
	if ((*bank_out)->driver != &tms470r1f05_flash) {
		command_print(cmd, "bank %u is not a tms470r1f05 bank", num);
		return ERROR_COMMAND_ARGUMENT_INVALID;
	}
	return ERROR_OK;
}

/* Optional trailing words on psa and psa_range: "sw", "regopt". */
static int f05_psa_flags(struct command_invocation *cmd, unsigned int from,
			 uint32_t *flags)
{
	*flags = 0;
	for (unsigned int i = from; i < CMD_ARGC; i++) {
		if (strcmp(CMD_ARGV[i], "sw") == 0)
			*flags |= F05_F_SW_PSA;
		else if (strcmp(CMD_ARGV[i], "regopt") == 0)
			*flags |= F05_F_MARGIN_REGOPT;
		else
			return ERROR_COMMAND_SYNTAX_ERROR;
	}
	return ERROR_OK;
}

static void f05_print_sigs(struct command_invocation *cmd,
			   const uint32_t *sigs, unsigned int n)
{
	char line[F05_MAX_SECTORS * 11 + 1];
	size_t at = 0;
	for (unsigned int i = 0; i < n; i++)
		at += snprintf(line + at, sizeof(line) - at, "%s0x%08" PRIx32,
			       i ? " " : "", sigs[i]);
	command_print(cmd, "%s", line);
}

COMMAND_HANDLER(f05_handle_ping)
{
	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;

	struct f05_kick k = { .op = F05_OP_PING, .timeout_ms = 5000 };
	r = f05_stub_kick(bank->target, priv->part, &k);
	command_print(CMD, "ping %s: %s (0x%08" PRIx32 "), ABI %u",
		      target_name(bank->target), f05_result_str(k.result),
		      k.result, F05_ABI_VERSION);
	return r;
}

/* psa <bank> [seed] [mode] [sw] [regopt]: per-sector signatures over every
 * sector of the die (all banks), in global sector order. The bank argument
 * selects the target. */
COMMAND_HANDLER(f05_handle_psa)
{
	if (CMD_ARGC < 1)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;

	uint32_t seed = 0, mode = 0, flags = 0;
	unsigned int at = 1;
	if (CMD_ARGC > at && isdigit((unsigned char)CMD_ARGV[at][0]))
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[at++], seed);
	if (CMD_ARGC > at && isdigit((unsigned char)CMD_ARGV[at][0]))
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[at++], mode);
	r = f05_psa_flags(CMD, at, &flags);
	if (r != ERROR_OK)
		return r;

	unsigned int n = part->n_sectors;
	uint8_t descs[F05_MAX_SECTORS * 16];
	for (unsigned int i = 0; i < n; i++) {
		struct f05_sector_desc d;
		f05_desc_for_sector(part, (int)i, &d);
		target_buffer_set_u32(bank->target, descs + 16 * i + 0, d.addr);
		target_buffer_set_u32(bank->target, descs + 16 * i + 4, d.len);
		target_buffer_set_u32(bank->target, descs + 16 * i + 8, d.bank);
		target_buffer_set_u32(bank->target, descs + 16 * i + 12, d.bse);
	}
	r = f05_stub_ensure(bank->target, part);
	if (r == ERROR_OK)
		r = f05_sram_write(bank->target, part, F05_STAGING, 16 * n, descs);
	if (r != ERROR_OK)
		return r;

	struct f05_kick k = {
		.op = F05_OP_PSA_BATCH, .length = n, .data_ptr = F05_STAGING,
		.flags = flags, .psa_mode = mode, .seed = seed,
		.timeout_ms = 60000,
	};
	r = f05_stub_kick(bank->target, part, &k);
	if (r != ERROR_OK)
		return r;

	uint32_t sigs[F05_MAX_SECTORS];
	for (unsigned int i = 0; i < n; i++) {
		r = target_read_u32(bank->target, F05_STAGING + 16 * n + 4 * i, &sigs[i]);
		if (r != ERROR_OK)
			return r;
	}
	f05_print_sigs(CMD, sigs, n);
	return ERROR_OK;
}

/* psa_range <bank> <addr> <len> [seed] [mode] [sw] [regopt] */
COMMAND_HANDLER(f05_handle_psa_range)
{
	if (CMD_ARGC < 3)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;

	uint32_t addr, len, seed = 0, mode = 0, flags = 0;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], addr);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	unsigned int at = 3;
	if (CMD_ARGC > at && isdigit((unsigned char)CMD_ARGV[at][0]))
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[at++], seed);
	if (CMD_ARGC > at && isdigit((unsigned char)CMD_ARGV[at][0]))
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[at++], mode);
	r = f05_psa_flags(CMD, at, &flags);
	if (r != ERROR_OK)
		return r;

	int sec = f05_sector_of_offset(part, addr);
	int sec_end = len ? f05_sector_of_offset(part, addr + len - 1) : -1;
	if (sec < 0 || sec_end < 0 ||
	    part->sectors[sec].bank != part->sectors[sec_end].bank) {
		command_print(CMD, "range must lie in flash, within one bank");
		return ERROR_COMMAND_ARGUMENT_INVALID;
	}
	int bidx = part->sectors[sec].bank;

	struct f05_kick k = {
		.op = F05_OP_PSA, .flags = flags, .psa_mode = mode, .seed = seed,
		.one = { addr, len, (uint32_t)bidx,
			 f05_bse_for_range(part, bidx, addr, len) },
		.timeout_ms = 30000,
	};
	r = f05_stub_kick(bank->target, part, &k);
	if (r != ERROR_OK)
		return r;
	command_print(CMD, "0x%08" PRIx32, k.status[0]);
	return ERROR_OK;
}

/* margin_dump <bank> <addr> <len> <mode> <file> [regopt]: read a range
 * through the stub in read mode 0, 1 (margin 0) or 2 (margin 1) and save
 * it, for comparing margin reads byte by byte. */
COMMAND_HANDLER(f05_handle_margin_dump)
{
	if (CMD_ARGC < 5 || CMD_ARGC > 6)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;

	uint32_t addr, len, mode, flags = 0;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], addr);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[3], mode);
	if (CMD_ARGC == 6) {
		if (strcmp(CMD_ARGV[5], "regopt") != 0)
			return ERROR_COMMAND_SYNTAX_ERROR;
		flags |= F05_F_MARGIN_REGOPT;
	}
	if ((addr | len) & 3u || len == 0 || mode > 2)
		return ERROR_COMMAND_ARGUMENT_INVALID;

	uint8_t *buf = malloc(len);
	if (!buf)
		return ERROR_FAIL;
	for (uint32_t done = 0; r == ERROR_OK && done < len; ) {
		uint32_t a = addr + done;
		int sec = f05_sector_of_offset(part, a);
		if (sec < 0) {
			command_print(CMD, "0x%08" PRIx32 " is not in flash", a);
			r = ERROR_COMMAND_ARGUMENT_INVALID;
			break;
		}
		int bidx = part->sectors[sec].bank;
		uint32_t bbase, blen;
		f05_bank_range(part, bidx, &bbase, &blen);
		uint32_t n = len - done;
		if (n > 0x4000)
			n = 0x4000;
		if (a + n > bbase + blen)
			n = bbase + blen - a;
		struct f05_kick k = {
			.op = F05_OP_READ, .flags = flags, .psa_mode = mode,
			.one = { a, n, (uint32_t)bidx,
				 f05_bse_for_range(part, bidx, a, n) },
			.timeout_ms = 30000,
		};
		r = f05_stub_kick(bank->target, part, &k);
		if (r == ERROR_OK)
			r = target_read_buffer(bank->target, F05_STAGING, n, buf + done);
		done += n;
	}
	if (r == ERROR_OK) {
		FILE *f = fopen(CMD_ARGV[4], "wb");
		if (!f || fwrite(buf, 1, len, f) != len)
			r = ERROR_FAIL;
		if (f)
			fclose(f);
		if (r == ERROR_OK)
			command_print(CMD, "wrote %" PRIu32 " bytes, mode %" PRIu32,
				      len, mode);
	}
	free(buf);
	return r;
}

/* psa_file <file> [seed] [part]: host-only, in the format of `psa`. */
COMMAND_HANDLER(f05_handle_psa_file)
{
	if (CMD_ARGC < 1 || CMD_ARGC > 3)
		return ERROR_COMMAND_SYNTAX_ERROR;

	uint32_t seed = 0;
	if (CMD_ARGC > 1)
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], seed);
	const struct f05_part *part = f05_part_default();
	if (CMD_ARGC > 2) {
		part = f05_part_by_name(CMD_ARGV[2]);
		if (!part) {
			command_print(CMD, "unknown part %s", CMD_ARGV[2]);
			return ERROR_COMMAND_ARGUMENT_INVALID;
		}
	}
	uint32_t size = f05_flash_size(part);

	FILE *f = fopen(CMD_ARGV[0], "rb");
	if (!f) {
		command_print(CMD, "cannot open %s", CMD_ARGV[0]);
		return ERROR_FAIL;
	}
	uint8_t *img = malloc(size);
	if (!img) {
		fclose(f);
		return ERROR_FAIL;
	}
	size_t n = fread(img, 1, size, f);
	int oversized = (fgetc(f) != EOF);
	fclose(f);

	if (oversized) {
		command_print(CMD, "%s is larger than the 0x%" PRIx32 "-byte %s flash",
			      CMD_ARGV[0], size, part->name);
		free(img);
		return ERROR_FAIL;
	}

	uint32_t sigs[F05_MAX_SECTORS];
	int rc = f05_psa_image_map(part, img, n, seed, sigs);
	free(img);
	if (rc != 0)
		return ERROR_FAIL;
	f05_print_sigs(CMD, sigs, part->n_sectors);
	return ERROR_OK;
}

/* The four words `image` would write into guard row `g`, read from every
 * image section that overlaps the row. Bytes no section covers stay 0xFF. */
static int f05_image_guard_words(const struct f05_part *part, int g,
				 struct image *image, uint32_t out[F05_KEY_WORDS])
{
	uint32_t gb = part->guard[g][0];
	uint8_t row[4 * F05_KEY_WORDS];
	memset(row, 0xFF, sizeof(row));

	for (unsigned int s = 0; s < image->num_sections; s++) {
		uint64_t sb = image->sections[s].base_address;
		uint64_t se = sb + image->sections[s].size;
		uint64_t lo = sb > gb ? sb : gb;
		uint64_t hi = se < (uint64_t)gb + sizeof(row) ? se : (uint64_t)gb + sizeof(row);
		if (lo >= hi)
			continue;
		size_t got = 0;
		int r = image_read_section(image, (int)s, lo - sb, (uint32_t)(hi - lo),
					   row + (lo - gb), &got);
		if (r != ERROR_OK || got != hi - lo)
			return ERROR_FAIL;
	}
	return f05_keys_from_image(part, g, row, gb, sizeof(row), out) == 0
		? ERROR_OK : ERROR_FAIL;
}

/* keys_allow <bank> <k0> <k1> <k2> <k3> <image> [address [type]]: opt in,
 * for the next write on this target only, to writing key rows whose words
 * equal these. The image (arguments as for `flash write_image`) is checked
 * here, so a mismatch is refused before `program` erases anything; the
 * write checks the words again against what it is given. */
COMMAND_HANDLER(f05_handle_keys_allow)
{
	if (CMD_ARGC < 2 + F05_KEY_WORDS || CMD_ARGC > 4 + F05_KEY_WORDS)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	const struct f05_part *part = priv->part;
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);
	if (!ctx)
		return ERROR_FAIL;

	uint32_t keys[F05_KEY_WORDS];
	for (int i = 0; i < F05_KEY_WORDS; i++)
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1 + i], keys[i]);

	/* A refused or failed opt-in also clears an earlier one. */
	ctx->keys_allowed = false;

	struct image image;
	image.base_address_set = false;
	image.start_address_set = false;
	if (CMD_ARGC > 2 + F05_KEY_WORDS) {
		target_addr_t base;
		COMMAND_PARSE_ADDRESS(CMD_ARGV[2 + F05_KEY_WORDS], base);
		image.base_address_set = true;
		image.base_address = base;
	}
	r = image_open(&image, CMD_ARGV[1 + F05_KEY_WORDS],
		       CMD_ARGC > 3 + F05_KEY_WORDS ? CMD_ARGV[3 + F05_KEY_WORDS] : NULL);
	if (r != ERROR_OK)
		return r;

	int rows = 0;
	for (int g = 0; g < F05_MAX_GUARDS && r == ERROR_OK; g++) {
		if (!part->guard[g][1])
			continue;
		uint32_t img[F05_KEY_WORDS];
		r = f05_image_guard_words(part, g, &image, img);
		if (r != ERROR_OK)
			break;
		bool blank = true;
		for (int i = 0; i < F05_KEY_WORDS; i++)
			blank = blank && img[i] == 0xFFFFFFFFu;
		if (blank)
			continue;
		rows++;
		if (f05_keys_check(keys, img) == F05_KEYS_REFUSE) {
			command_print(CMD, "the image's words at 0x%08" PRIx32
				      " (%08" PRIx32 " %08" PRIx32 " %08" PRIx32
				      " %08" PRIx32 ") differ from the given words; "
				      "keys_allow refused", part->guard[g][0],
				      img[0], img[1], img[2], img[3]);
			r = ERROR_FAIL;
		}
	}
	image_close(&image);
	if (r != ERROR_OK)
		return r;
	if (!rows) {
		command_print(CMD, "the image leaves every key row blank; "
			      "keys_allow not needed, not set");
		return ERROR_OK;
	}

	memcpy(ctx->keys, keys, sizeof(keys));
	ctx->keys_allowed = true;
	command_print(CMD, "keys_allow set on %s for the next write (the image's "
		      "key words match); cleared by that write or a reset",
		      target_name(bank->target));
	return ERROR_OK;
}

/* unlock_keys <bank> [k0 k1 k2 k3]: show, or set, the keys the driver
 * unlocks this target's flash with (its stored FMPKEY row). */
COMMAND_HANDLER(f05_handle_unlock_keys)
{
	if (CMD_ARGC != 1 && CMD_ARGC != 1 + F05_KEY_WORDS)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);
	if (!ctx)
		return ERROR_FAIL;
	if (CMD_ARGC > 1) {
		uint32_t keys[F05_KEY_WORDS];
		for (int i = 0; i < F05_KEY_WORDS; i++)
			COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1 + i], keys[i]);
		memcpy(ctx->unlock, keys, sizeof(keys));
	}
	command_print(CMD, "unlock keys on %s: %08" PRIx32 " %08" PRIx32 " %08"
		      PRIx32 " %08" PRIx32, target_name(bank->target),
		      ctx->unlock[0], ctx->unlock[1], ctx->unlock[2],
		      ctx->unlock[3]);
	return ERROR_OK;
}

/* keymatch <bank>: run the key match alone and decode FMBBUSY. */
/* keymatch <bank> [addr [k0 k1 k2 k3]]: match keys alone, with this
 * bank selected in FMMAC2. addr defaults to the part's key row and the
 * keys to the allowed keys (or all ones). Prints FMBBUSY before and
 * after. A mismatching key clears the match state (SPNU213B §3.4.2). */
COMMAND_HANDLER(f05_handle_keymatch)
{
	if (CMD_ARGC != 1 && CMD_ARGC != 2 && CMD_ARGC != 6)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;

	struct f05_kick k = { .op = F05_OP_KEYMATCH, .timeout_ms = 5000 };
	k.one.bank = (uint32_t)priv->bank_idx;
	if (CMD_ARGC >= 2) {
		k.key_override = true;
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], k.key_row);
		for (int i = 0; i < F05_KEY_WORDS; i++) {
			if (CMD_ARGC == 6)
				COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2 + i], k.keys[i]);
			else
				k.keys[i] = 0xFFFFFFFFu;
		}
		if (k.key_row & 3u)
			return ERROR_COMMAND_ARGUMENT_INVALID;
	}
	r = f05_stub_kick(bank->target, priv->part, &k);
	command_print(CMD, "keymatch bank %d row 0x%08" PRIx32 ": FMBBUSY 0x%04"
		      PRIx32 " -> 0x%04" PRIx32 ", PROTL2DIS %s",
		      priv->bank_idx,
		      k.key_override ? k.key_row : priv->part->key_row,
		      k.status[1] & 0xFFFFu, k.status[0] & 0xFFFFu,
		      (k.status[0] & (1u << 15)) ? "1 (keys matched)" : "0");
	return r;
}

/* clock <bank> [gcr_n|-|managed] [spin]: run OP_CLOCK. Writes GCR_N when
 * a value is given ("-" or no value leaves it), then spins `spin` loops
 * (default 0). "managed" runs the spin through the same SYSCLK handling as
 * every flash op (f05_stub_kick), so it measures the clock flash
 * operations run at. Prints GCR_N before/after, the RTICNTR delta and the host time of
 * the whole op, for the SYSCLK measurement (bench B1-10). */
COMMAND_HANDLER(f05_handle_clock)
{
	if (CMD_ARGC < 1 || CMD_ARGC > 3)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;

	struct f05_kick k = { .op = F05_OP_CLOCK, .timeout_ms = 60000 };
	bool managed = CMD_ARGC >= 2 && strcmp(CMD_ARGV[1], "managed") == 0;
	if (CMD_ARGC >= 2 && !managed && strcmp(CMD_ARGV[1], "-") != 0) {
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], k.addr);
		if (k.addr > 0xFFFF) {
			command_print(CMD, "GCR_N is 16 bits");
			return ERROR_COMMAND_ARGUMENT_INVALID;
		}
		k.flags |= F05_F_CLOCK_SET;
	}
	if (CMD_ARGC == 3)
		COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], k.length);

	/* Stage first, so the timed kick is only the op itself. */
	r = f05_stub_ensure(bank->target, priv->part);
	if (r != ERROR_OK)
		return r;
	int64_t t0 = timeval_ms();
	r = managed ? f05_stub_kick(bank->target, priv->part, &k)
		    : f05_stub_kick_raw(bank->target, priv->part, &k);
	int64_t dt = timeval_ms() - t0;
	command_print(CMD, "clock %s: %s, GCR_N 0x%04" PRIx32 " -> 0x%04" PRIx32
		      ", spin %" PRIu32 ", RTICNTR 0x%08" PRIx32 " -> 0x%08" PRIx32
		      ", host %" PRId64 " ms",
		      target_name(bank->target), f05_result_str(k.result),
		      k.status[0], k.status[1], k.length, k.status[2],
		      k.status[3], dt);
	return r;
}

/* fmregs <bank>: the documented flash control registers (SPNU213B §4,
 * Tables 2 and 3) for this bank, read over JTAG in configuration mode. */
COMMAND_HANDLER(f05_handle_fmregs)
{
	static const struct { const char *name; uint32_t off; } regs[] = {
		{ "FMBAC1",   0x0000 }, { "FMBAC2",   0x0004 },
		{ "FMBSEA",   0x0008 }, { "FMBSEB",   0x000C },
		{ "FMBRDY",   0x0010 }, { "FMREGOPT", 0x1C00 },
		{ "FMBBUSY",  0x1C08 }, { "FMPRDY",   0x2814 },
		{ "FMMAC1",   0x3C00 }, { "FMMAC2",   0x3C04 },
		{ "FMPAGP",   0x3C08 }, { "FMMSTAT",  0x3C0C },
	};

	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	struct target *t = bank->target;
	uint32_t fm = priv->part->fm_base;

	r = f05_halt(t);
	if (r != ERROR_OK)
		return r;

	uint32_t glb = 0, mac2 = 0, gcr = 0;
	bool slowed = f05_clock_slow(t, priv->part, &gcr);
	r = target_read_u32(t, SYS_GLBCTRL, &glb);
	if (r != ERROR_OK)
		goto out;
	/* SPNU189H §9.26 FLCONFIG: the flash registers are readable only in
	 * configuration mode (SPNU213B §4.2). */
	r = f05_wr32(t, SYS_GLBCTRL, glb | GLBCTRL_FLCONFIG);
	if (r == ERROR_OK)
		r = target_read_u32(t, fm + 0x3C04, &mac2);
	if (r == ERROR_OK) {
		/* SPNU213B §4.12: select this bank for the per-bank registers. */
		r = f05_wr32(t, fm + 0x3C04, (mac2 & 0xFFF8u) | (uint32_t)priv->bank_idx);
	}

	for (size_t i = 0; r == ERROR_OK && i < ARRAY_SIZE(regs); i++) {
		uint32_t v = 0;
		r = target_read_u32(t, fm + regs[i].off, &v);
		if (r == ERROR_OK)
			command_print(CMD, "%-9s 0x%08" PRIx32 " = 0x%08" PRIx32,
				      regs[i].name, fm + regs[i].off, v);
	}

	/* SPNU213B §4.12: restore the bank selection. */
	f05_wr32(t, fm + 0x3C04, mac2 & 0xFFFFu);
	/* SPNU189H §9.26: restore GLBCTRL, leaving configuration mode. */
	f05_wr32(t, SYS_GLBCTRL, glb);
out:
	if (slowed)
		f05_clock_restore(t, gcr);
	return r;
}

/* Parse "<bank> <local sector>" into the sector's descriptor. */
static int f05_sector_arg(struct command_invocation *cmd,
			  struct flash_bank **bank, struct f05_sector_desc *d,
			  int *global)
{
	int r = f05_bank_arg(cmd, CMD_ARGV[0], bank);
	if (r != ERROR_OK)
		return r;
	unsigned int s;
	COMMAND_PARSE_NUMBER(uint, CMD_ARGV[1], s);
	if (s >= (*bank)->num_sectors)
		return ERROR_COMMAND_ARGUMENT_INVALID;
	struct tms470r1f05_bank *priv = (*bank)->driver_priv;
	*global = priv->first_global + (int)s;
	f05_desc_for_sector(priv->part, *global, d);
	return ERROR_OK;
}

/* validate <bank> <sector>: the CSM validate sector command alone
 * (SPNU213B §3.3.7), which reports depleted bits. */
COMMAND_HANDLER(f05_handle_validate)
{
	if (CMD_ARGC != 2)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank;
	struct f05_sector_desc d;
	int g;
	int r = f05_sector_arg(CMD, &bank, &d, &g);
	if (r != ERROR_OK)
		return r;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	struct f05_kick k = { .op = F05_OP_VALIDATE, .timeout_ms = 20000 };
	k.one.addr = d.addr;
	k.one.len = d.len;
	k.one.bank = d.bank;
	k.one.bse = d.bse;
	r = f05_stub_kick(bank->target, priv->part, &k);
	command_print(CMD, "validate global sector %d: %s (0x%08" PRIx32
		      "), FMMSTAT 0x%04" PRIx32, g, f05_result_str(k.result),
		      k.result, k.fmmstat);
	return r;
}

/* erase_interrupt <bank> <sector> <ms>: bench B4 only. Start ERASE of one
 * sector, halt the CPU after <ms> (the flash state machine runs on), then
 * software-reset the chip from SRAM as `release` does. A reset during an
 * erase can leave depleted bits (SPNU213B §3.3.7); this exists to test
 * that. Not for normal use. */
COMMAND_HANDLER(f05_handle_erase_interrupt)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank;
	struct f05_sector_desc d;
	int g;
	int r = f05_sector_arg(CMD, &bank, &d, &g);
	if (r != ERROR_OK)
		return r;
	unsigned int ms;
	COMMAND_PARSE_NUMBER(uint, CMD_ARGV[2], ms);
	if (ms < 1 || ms > 60000)
		return ERROR_COMMAND_ARGUMENT_INVALID;
	struct tms470r1f05_bank *priv = bank->driver_priv;
	struct target *t = bank->target;

	/* The timeout path does not read the mailbox, so result stays
	 * UNRUN unless the erase finished. */
	struct f05_kick k = { .op = F05_OP_ERASE, .timeout_ms = (int)ms,
			      .result = F05_RESULT_UNRUN };
	k.one.addr = d.addr;
	k.one.len = d.len;
	k.one.bank = d.bank;
	k.one.bse = d.bse;
	LOG_WARNING("tms470r1f05: interrupting an erase of global sector %d "
		    "after %u ms (bench B4)", g, ms);
	int64_t t0 = timeval_ms();
	r = f05_stub_kick(t, priv->part, &k);
	int64_t dt = timeval_ms() - t0;
	if (k.result != F05_RESULT_UNRUN || r == ERROR_OK) {
		command_print(CMD, "erase_interrupt global sector %d: the erase "
			      "finished first (%s, %" PRId64 " ms); nothing "
			      "interrupted", g, f05_result_str(k.result), dt);
		return r;
	}
	uint32_t st = 0;
	target_read_u32(t, priv->part->fm_base + 0x3C0Cu, &st);
	command_print(CMD, "erase_interrupt global sector %d: halted after %"
		      PRId64 " ms, FMMSTAT 0x%04" PRIx32 " (BUSY %d, ERS %d)",
		      g, dt, st & 0xFFFFu, !!(st & 0x100u), !!(st & 0x80u));
	return f05_release(t, CMD);
}

COMMAND_HANDLER(f05_handle_teardown)
{
	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;

	struct flash_bank *bank;
	int r = f05_bank_arg(CMD, CMD_ARGV[0], &bank);
	if (r != ERROR_OK)
		return r;
	return f05_teardown(bank->target);
}

/* Look up a bank without probing it: probing halts the target, and at
 * shutdown that left a chip whose stub was never staged frozen in debug
 * state. */
static struct flash_bank *f05_bank_noprobe(struct command_invocation *cmd,
					   const char *arg)
{
	unsigned int num;
	if (parse_uint(arg, &num) != ERROR_OK)
		return NULL;
	struct flash_bank *bank = get_flash_bank_by_num_noprobe(num);
	if (!bank || bank->driver != &tms470r1f05_flash) {
		command_print(cmd, "bank %u is not a tms470r1f05 bank", num);
		return NULL;
	}
	return bank;
}

COMMAND_HANDLER(f05_handle_release)
{
	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank = f05_bank_noprobe(CMD, CMD_ARGV[0]);
	if (!bank)
		return ERROR_COMMAND_ARGUMENT_INVALID;
	return f05_release(bank->target, CMD);
}

/* staged <bank>: 1 if the stub is in this chip's SRAM, else 0. */
COMMAND_HANDLER(f05_handle_staged)
{
	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank = f05_bank_noprobe(CMD, CMD_ARGV[0]);
	if (!bank)
		return ERROR_COMMAND_ARGUMENT_INVALID;
	struct f05_stub_ctx *ctx = f05_ctx_get(bank->target);
	command_print(CMD, "%d", (ctx && ctx->sram_used) ? 1 : 0);
	return ERROR_OK;
}

static const struct command_registration f05_exec_command_handlers[] = {
	{
		.name = "ping",
		.handler = f05_handle_ping,
		.mode = COMMAND_EXEC,
		.usage = "bank_id",
		.help = "Run the stub's PING and report the result code.",
	},
	{
		.name = "psa",
		.handler = f05_handle_psa,
		.mode = COMMAND_EXEC,
		.usage = "bank_id [seed] [mode] [sw] [regopt]",
		.help = "Per-sector PSA over every sector of the die. mode 0 "
			"normal, 1 read margin 0, 2 read margin 1. 'sw' uses the "
			"software PSA; 'regopt' enters margin through FMREGOPT.",
	},
	{
		.name = "psa_range",
		.handler = f05_handle_psa_range,
		.mode = COMMAND_EXEC,
		.usage = "bank_id address length [seed] [mode] [sw] [regopt]",
		.help = "PSA over one address range within one bank.",
	},
	{
		.name = "psa_file",
		.handler = f05_handle_psa_file,
		.mode = COMMAND_ANY,
		.usage = "filename [seed] [part]",
		.help = "Host-side per-sector PSA of an image file, in the "
			"format of 'psa'. Touches no target.",
	},
	{
		.name = "keys_allow",
		.handler = f05_handle_keys_allow,
		.mode = COMMAND_EXEC,
		.usage = "bank_id k0 k1 k2 k3 filename [address [type]]",
		.help = "Allow the next write to program key rows, only if the "
			"image's key words equal these. Cleared by that write or "
			"a reset.",
	},
	{
		.name = "unlock_keys",
		.handler = f05_handle_unlock_keys,
		.mode = COMMAND_EXEC,
		.usage = "bank_id [k0 k1 k2 k3]",
		.help = "Show or set the keys the driver unlocks the flash with "
			"(the part's stored key row). All ones on a blank part.",
	},
	{
		.name = "keymatch",
		.handler = f05_handle_keymatch,
		.mode = COMMAND_EXEC,
		.usage = "bank_id [address [k0 k1 k2 k3]]",
		.help = "Match the protection keys alone, with this bank "
			"selected, and print FMBBUSY before and after.",
	},
	{
		.name = "margin_dump",
		.handler = f05_handle_margin_dump,
		.mode = COMMAND_EXEC,
		.usage = "bank_id address length mode filename [regopt]",
		.help = "Read a range through the stub in read mode 0, 1 or 2 "
			"(margin 0/1) and save it to a file.",
	},
	{
		.name = "clock",
		.handler = f05_handle_clock,
		.mode = COMMAND_EXEC,
		.usage = "bank_id [gcr_n|-|managed] [spin]",
		.help = "Write GCR_N from the stub (optional), spin, and report "
			"GCR_N, RTICNTR and the host time (SYSCLK measurement).",
	},
	{
		.name = "fmregs",
		.handler = f05_handle_fmregs,
		.mode = COMMAND_EXEC,
		.usage = "bank_id",
		.help = "Print the documented flash control registers.",
	},
	{
		.name = "validate",
		.handler = f05_handle_validate,
		.mode = COMMAND_EXEC,
		.usage = "bank_id sector",
		.help = "Run the CSM validate sector command alone; reports "
			"depleted bits.",
	},
	{
		.name = "erase_interrupt",
		.handler = f05_handle_erase_interrupt,
		.mode = COMMAND_EXEC,
		.usage = "bank_id sector ms",
		.help = "Bench only: start an erase, halt after ms, then "
			"software-reset the chip. Can leave depleted bits.",
	},
	{
		.name = "teardown",
		.handler = f05_handle_teardown,
		.mode = COMMAND_EXEC,
		.usage = "bank_id",
		.help = "Remove the completion watchpoint and forget stub state.",
	},
	{
		.name = "staged",
		.handler = f05_handle_staged,
		.mode = COMMAND_EXEC,
		.usage = "bank_id",
		.help = "Print 1 if the stub is staged on this bank's chip.",
	},
	{
		.name = "release",
		.handler = f05_handle_release,
		.mode = COMMAND_EXEC,
		.usage = "bank_id",
		.help = "If the stub was staged, tear it down and "
			"software-reset the chip so its firmware restarts.",
	},
	COMMAND_REGISTRATION_DONE
};

static const struct command_registration f05_command_handlers[] = {
	{
		.name = "tms470r1f05",
		.mode = COMMAND_ANY,
		.help = "TMS470R1 F05 flash command group",
		.usage = "",
		.chain = f05_exec_command_handlers,
	},
	COMMAND_REGISTRATION_DONE
};

const struct flash_driver tms470r1f05_flash = {
	.name = "tms470r1f05",
	.commands = f05_command_handlers,
	.flash_bank_command = tms470r1f05_flash_bank_command,
	.erase = tms470r1f05_erase,
	.protect = tms470r1f05_protect,
	.write = tms470r1f05_write,
	.read = default_flash_read,
	.verify = tms470r1f05_verify,
	.probe = tms470r1f05_probe,
	.auto_probe = tms470r1f05_auto_probe,
	.erase_check = tms470r1f05_erase_check,
	.protect_check = tms470r1f05_protect_check,
	.info = tms470r1f05_info,
	.free_driver_priv = default_flash_free_driver_priv,
};
