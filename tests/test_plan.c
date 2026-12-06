/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include "minunit.h"
#include "tms470r1f05_layout.h"

MU_MAIN(
	const struct f05_part *P = f05_part_default();
	struct f05_write_plan p;
	int rc;

	/* Aligned single chunk, well under the chunk cap. */
	rc = f05_plan_write(P, 0x1000, 0x800, &p);
	MU_ASSERT_INT("small aligned write succeeds", 0, rc);
	MU_ASSERT_INT("one chunk", 1, p.nchunks);
	MU_ASSERT_U32("no head pad", 0, p.head_pad);
	MU_ASSERT_U32("no tail pad", 0, p.tail_pad);
	MU_ASSERT_U32("chunk offset", 0x1000, p.chunks[0].flash_offset);
	MU_ASSERT_U32("chunk length", 0x800, p.chunks[0].len);

	/* Exactly two full chunks. */
	rc = f05_plan_write(P, 0x0, 2 * F05_WRITE_CHUNK, &p);
	MU_ASSERT_INT("two-chunk write succeeds", 0, rc);
	MU_ASSERT_INT("two chunks", 2, p.nchunks);
	MU_ASSERT_U32("chunk0 len", F05_WRITE_CHUNK, p.chunks[0].len);
	MU_ASSERT_U32("chunk1 offset", F05_WRITE_CHUNK, p.chunks[1].flash_offset);
	MU_ASSERT_U32("chunk1 len", F05_WRITE_CHUNK, p.chunks[1].len);

	/* A write straddling the 0x40000 bank boundary must split there,
	 * even though 0x2000 bytes would otherwise fit in one chunk. */
	rc = f05_plan_write(P, 0x3F000, 0x2000, &p);
	MU_ASSERT_INT("straddling write succeeds", 0, rc);
	MU_ASSERT_INT("splits into two", 2, p.nchunks);
	MU_ASSERT_U32("first ends at bank edge", 0x3F000, p.chunks[0].flash_offset);
	MU_ASSERT_U32("first length", 0x1000, p.chunks[0].len);
	MU_ASSERT_U32("second starts at bank edge", 0x40000, p.chunks[1].flash_offset);
	MU_ASSERT_U32("second length", 0x1000, p.chunks[1].len);

	/* Unaligned head: the plan widens down to a word boundary and tells
	 * the caller how many leading bytes it must pre-read and preserve. */
	rc = f05_plan_write(P, 0x1003, 5, &p);
	MU_ASSERT_INT("unaligned write succeeds", 0, rc);
	MU_ASSERT_U32("head pad is 3", 3, p.head_pad);
	MU_ASSERT_U32("chunk starts word aligned", 0x1000, p.chunks[0].flash_offset);
	MU_ASSERT_U32("length covers 0x1000..0x1008", 8, p.chunks[0].len);
	MU_ASSERT_U32("tail pad is 0", 0, p.tail_pad);

	/* Unaligned tail only. */
	rc = f05_plan_write(P, 0x1000, 5, &p);
	MU_ASSERT_INT("tail-unaligned write succeeds", 0, rc);
	MU_ASSERT_U32("no head pad", 0, p.head_pad);
	MU_ASSERT_U32("tail pad is 3", 3, p.tail_pad);
	MU_ASSERT_U32("length rounded up", 8, p.chunks[0].len);

	/* Every chunk must carry a staging-buffer address inside RAM_BUF. */
	rc = f05_plan_write(P, 0x0, 3 * F05_WRITE_CHUNK, &p);
	MU_ASSERT_INT("three chunks", 3, p.nchunks);
	for (int i = 0; i < p.nchunks; i++) {
		MU_ASSERT("chunk buffer address is RAM_BUF",
			  p.chunks[i].buf_addr == F05_BUF_ADDR);
		MU_ASSERT("chunk fits the staging buffer",
			  p.chunks[i].len <= F05_BUF_SIZE);
		MU_ASSERT("chunk length is word aligned",
			  (p.chunks[i].len & 3u) == 0);
	}

	/* Rejections. */
	MU_ASSERT_INT("zero-length write rejected", -1, f05_plan_write(P, 0x1000, 0, &p));
	MU_ASSERT_INT("write past end rejected", -1,
		      f05_plan_write(P, f05_flash_size(P) - 4, 8, &p));
	MU_ASSERT_INT("offset past end rejected", -1,
		      f05_plan_write(P, f05_flash_size(P), 4, &p));

	/* A whole-device write must fit the fixed chunk array. */
	rc = f05_plan_write(P, 0x0, f05_flash_size(P), &p);
	MU_ASSERT_INT("full-device write succeeds", 0, rc);
	MU_ASSERT_INT("full device is 32 chunks",
		      (int)(f05_flash_size(P) / F05_WRITE_CHUNK), p.nchunks);
	MU_ASSERT("chunk array is large enough", p.nchunks <= F05_MAX_CHUNKS);
)
