/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Prints the per-sector PSA map of a 512 KB all-0xFF device, in the
 * exact format of the driver's `tms470r1f05 psa_file`, so smoke_dummy.sh
 * can compare the two implementations directly. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tms470r1f05_layout.h"
#include "tms470r1f05_psa.h"

int main(void)
{
	const struct f05_part *P = f05_part_default();
	const uint32_t FS = f05_flash_size(P);
	uint8_t *img = malloc(FS);
	if (!img)
		return 2;
	memset(img, 0xFF, FS);

	uint32_t sigs[F05_MAX_SECTORS];
	if (f05_psa_image_map(P, img, FS, 0, sigs) != 0) {
		free(img);
		return 2;
	}
	free(img);

	for (unsigned i = 0; i < P->n_sectors; i++)
		printf("%s0x%08x", i ? " " : "", sigs[i]);
	printf("\n");
	return 0;
}
