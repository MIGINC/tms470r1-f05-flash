/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for stub/f05_logic.c. The PSA here and src/tms470r1f05_psa.c
 * are two separately written implementations of SPNU501H App. D; they
 * must agree. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "minunit.h"
#include "f05_logic.h"
#include "tms470r1f05_psa.h"

/* Fake target memory: a big-endian byte image based at g_base. */
static const uint8_t *g_mem;
static uint32_t g_base, g_len;

static uint32_t fake_read(uint32_t addr)
{
	uint32_t o = addr - g_base, v = 0;
	for (int j = 0; j < 4; j++)
		v = (v << 8) | ((o + (uint32_t)j < g_len) ? g_mem[o + j] : 0xFFu);
	return v;
}

static uint8_t *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		printf("FATAL: cannot open fixture %s\n", path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *buf = malloc((size_t)n);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n)
		exit(2);
	fclose(f);
	*len = (size_t)n;
	return buf;
}

static void psa_agrees(const char *path, uint32_t base)
{
	size_t n;
	uint8_t *d = slurp(path, &n);
	g_mem = d; g_base = base; g_len = (uint32_t)n;
	MU_ASSERT_U32(path, f05_psa(d, n, 0),
		      f05_psa_range(0, fake_read, base, (uint32_t)n, NULL));
	MU_ASSERT_U32("seeded", f05_psa(d, n, 0x12345678u),
		      f05_psa_range(0x12345678u, fake_read, base, (uint32_t)n, NULL));
	free(d);
}

MU_MAIN(
	/* PSA agreement on the synthetic fixtures. */
	psa_agrees("build/pattern_f05a0001_1000.bin", 0x10000);
	psa_agrees("build/pattern_f05a0002_4000.bin", 0x20000);
	MU_ASSERT_U32("step from 0", 0xDEADBEEFu, f05_psa_step(0, 0xDEADBEEFu));
	MU_ASSERT_U32("step folds taps", 0x00400007u, f05_psa_step(0x80000000u, 0));
	{
		static const uint8_t t[20] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
					       11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
		g_mem = t; g_base = 0x20000; g_len = sizeof(t);
		MU_ASSERT_U32("odd tail ignored",
			      f05_psa_range(0, fake_read, 0x20000, 16, NULL),
			      f05_psa_range(0, fake_read, 0x20000, 19, NULL));
	}

	/* Guard-skipping PSA matches the host image map on the VF67A. */
	{
		const struct f05_part *P = f05_part_default();
		uint32_t FS = f05_flash_size(P);
		uint8_t *img = malloc(FS);
		uint32_t x = 0xF05A0004u;
		for (uint32_t i = 0; i < FS; i++) {
			x ^= x << 13; x ^= x >> 17; x ^= x << 5;
			img[i] = (uint8_t)x;
		}
		uint32_t sigs[F05_MAX_SECTORS];
		MU_ASSERT_INT("host map", 0, f05_psa_image_map(P, img, FS, 0, sigs));
		g_mem = img; g_base = 0; g_len = FS;
		uint32_t guard[2][2];
		memcpy(guard, P->guard, sizeof(guard));
		for (unsigned i = 0; i < P->n_sectors; i++)
			MU_ASSERT_U32("stub sector PSA equals host map", sigs[i],
				      f05_psa_range(0, fake_read, P->sectors[i].base,
						    P->sectors[i].len, guard));
		free(img);
	}

	/* Clamp. */
	{
		const uint32_t g1[2][2] = { { 0x3FF0u, 16u }, { 0u, 0u } };
		uint32_t w[8];
		for (int i = 0; i < 8; i++)
			w[i] = 0x1000u + (uint32_t)i;
		/* Straddle: words at 0x3FE8..0x4004; 0x3FF0..0x3FFC guarded. */
		MU_ASSERT_U32("straddle count", 4, f05_clamp(g1, 0x3FE8u, w, 8, 0));
		MU_ASSERT_U32("before row untouched", 0x1001u, w[1]);
		MU_ASSERT_U32("row word 0 clamped", 0xFFFFFFFFu, w[2]);
		MU_ASSERT_U32("row word 3 clamped", 0xFFFFFFFFu, w[5]);
		MU_ASSERT_U32("after row untouched", 0x1006u, w[6]);

		for (int i = 0; i < 8; i++)
			w[i] = 0x2000u + (uint32_t)i;
		MU_ASSERT_U32("allow: nothing clamped", 0, f05_clamp(g1, 0x3FE8u, w, 8, 1));
		MU_ASSERT_U32("allow: not clamped", 0x2002u, w[2]);

		/* A blank key row is not clamped and not counted (bench B3-01). */
		for (int i = 0; i < 8; i++)
			w[i] = 0xFFFFFFFFu;
		w[3] = 0x12345678u;
		MU_ASSERT_U32("blank row words: not counted", 1,
			      f05_clamp(g1, 0x3FE8u, w, 8, 0));
		MU_ASSERT_U32("non-blank row word clamped", 0xFFFFFFFFu, w[3]);

		const uint32_t g2[2][2] = { { 0x1FF0u, 16u }, { 0x3FF0u, 16u } };
		uint32_t big[0x1000];
		for (int i = 0; i < 0x1000; i++)
			big[i] = 0;
		MU_ASSERT_U32("two guards, whole sector 0", 8,
			      f05_clamp(g2, 0, big, 0x1000, 0));
		MU_ASSERT_U32("guard 0 first word", 0xFFFFFFFFu, big[0x1FF0 / 4]);
		MU_ASSERT_U32("between guards", 0, big[0x2000 / 4]);
		MU_ASSERT_U32("guard 1 last word", 0xFFFFFFFFu, big[0x3FFC / 4]);
		MU_ASSERT_U32("outside guards: none", 0,
			      f05_clamp(g2, 0x40000u, big, 16, 0));
	}

	/* Descriptor checks. */
	{
		struct f05_desc d = { 0x40000u, 0x10000u, 1u, 1u };
		MU_ASSERT_INT("good desc", 1, f05_desc_ok(&d, 2));
		d.addr = 0x40002u;
		MU_ASSERT_INT("unaligned addr", 0, f05_desc_ok(&d, 2));
		d.addr = 0x40000u; d.len = 6u;
		MU_ASSERT_INT("unaligned len", 0, f05_desc_ok(&d, 2));
		d.len = 0u;
		MU_ASSERT_INT("zero len", 0, f05_desc_ok(&d, 2));
		d.len = 0x10000u; d.bank = 2u;
		MU_ASSERT_INT("bank past part", 0, f05_desc_ok(&d, 2));
		d.bank = 8u;
		MU_ASSERT_INT("bank 8", 0, f05_desc_ok(&d, 9));
		d.bank = 1u; d.bse = 0u;
		MU_ASSERT_INT("no sector enables", 0, f05_desc_ok(&d, 2));
		d.bse = 1u; d.addr = 0xFFFFF000u; d.len = 0x2000u;
		MU_ASSERT_INT("wraps", 0, f05_desc_ok(&d, 2));
		d.len = 0x1000u;
		MU_ASSERT_INT("ends exactly at top", 1, f05_desc_ok(&d, 2));
	}
)
