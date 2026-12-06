# Parts

Every TMS470R1 part whose datasheet names the F05 flash module was reviewed
for this table. A part is **in the table** only if it satisfies the stub's
SRAM map (32 KB of SRAM mapped at `0x00200000`, see `stub/f05_abi.h`).
That needs 32 KB of SRAM, and `0x00200000` must lie outside the flash's
decode space, which is eight times the largest bank (SPNU213B §5.3).
Page numbers are PDF pages.

| Part | Datasheet | In table | Status |
|---|---|---|---|
| TMS470R1VF67A | SPNS004I | yes | validated (`docs/bench.md`) |
| TMS470R1B768 | SPNS108B | yes | should work, untested |
| TMS470R1VF288 | SPNS095E | **no**, 16 KB SRAM | — |
| TMS470R1VF689 | SPNS001I | **no**, 16 KB SRAM | — |
| TMS470R1VF688 | SPNS001I | **no**, 12 KB SRAM | — |
| TMS470R1A256 | SPNS100B | **no**, 12 KB SRAM | — |
| TMS470R1A288 | SPNS106B | **no**, 16 KB SRAM | — |
| TMS470R1B1M | SPNS109A | **no**, flash decode space covers 0x00200000 | — |

All eight datasheets have an "F05 flash" section and refer to SPNU213. All
place the flash control registers at `0xFFE8_8000`–`0xFFE8_BFFF`, and all
make SRAM relocatable through memory selects 2 and 3, "within the range of
0x0000_0000 to 0xFFE0_0000".

Supporting the excluded parts would mean a smaller SRAM map (stub, mailbox
and staging within 12 KB) selected per part. That is an ABI change and a
separate decision; the facts below are recorded so it can be made later.

## In the table

### TMS470R1VF67A (SPNS004I)

- **Sectors:** Table 3 "Flash Sector Addresses". Bank 0: sectors 0–9
  (16K, 16K, 32K ×6, 16K, 16K), `0x00000`–`0x3FFFF`. Bank 1: sectors 0–3,
  64K each, `0x40000`–`0x7FFFF`. A 2K OTP sector overlays sector 0.
- **Flash control:** memory map table, `0xFFE8_8000`–`0xFFE8_BFFF`.
- **SRAM:** "RAM": 32K, one array, memory selects 2 and 3.
- **Keys:** "last four words of the first 8K sector". Table 3 makes sector 0
  16K, so this could mean `0x1FF0` or `0x3FF0`. **Bench B1-06 settles it at
  `0x3FF0`:** a match there sets PROTL2DIS, with either bank selected; a
  match at `0x1FF0` does not, and `0x1FF0` holds ordinary data. Only
  `0x3FF0` is guarded.
- **Other rows:** JTAG security module unlock code in OTP at `0x0000_01F8`
  (OTP is not programmed by this driver).

### TMS470R1B768 (SPNS108B)

- **Sectors:** Table 4 "B768 Flash Memory Banks and Sectors" (p14). Bank 0
  as the VF67A; bank 1: 4 × 64K at `0x40000`; bank 2: 4 × 64K at `0x80000`.
  768K, 18 sectors, no OTP row.
- **Flash control:** Table 5 (p15), `0xFFE8_8000`.
- **SRAM:** 48K, one array, memory selects 2 and 3 (RAM, p13). The
  datasheet does not say how the 48K is split between the two selects, so
  the memory-select programming for this part is unconfirmed.
- **Keys:** "last 4 words of the first 16K sector" (p13). Sector 0 is 16K:
  `0x3FF0`.
- **Other rows:** none stated (no MSM, no JSM).
- **Note:** the erase paragraph under Table 4 cites SPNU194 (the generic
  flash guide) where the rest of the datasheet cites SPNU213.

## Not in the table

### TMS470R1VF288 (SPNS095E, "Product Preview")

- **Sectors** (p18): bank 0 (32K): 4 × 8K at `0x0000`–`0x7FFF`; bank 1
  (256K): 4 × 64K at `0x40000`–`0x7FFFF`. The table leaves `0x8000`–`0x3FFFF`
  unmapped, although the front matter says "contiguous sectors". 2K OTP over
  sector 0.
- **Flash control:** Table 3 (p20), `0xFFE8_8000`.
- **SRAM:** 16K (Table 2, p16). **Below the 32K the ABI needs.**
- **Keys:** "last 4 words of the first 8K sector" (p17): `0x1FF0`.
- **Other rows:** MSM password "in the four words just before the flash
  protection keys" (p16): `0x1FE0`. JSM unlock code in OTP at `0x01F8`.

### TMS470R1VF689 / VF688 (SPNS001I)

- **Sectors** (p20): bank 0 (128K): 8K, 8K, 16K ×6, 8K, 8K; bank 1 (128K):
  4 × 32K at `0x20000`; bank 2 (VF689 only, 128K): 4 × 32K at `0x40000`.
  OTP mentioned but not located.
- **Flash control:** Table 4 (p22), `0xFFE8_8000`.
- **SRAM:** VF689 16K (Table 2, p18); VF688 12K (Table 3, p18). **Below
  32K.**
- **Keys:** "last 4 words of the first 8K sector" (p19): `0x1FF0`.
- **Other rows:** none stated.
- **Note:** the vault metadata gives this datasheet's literature number as
  SPNU189; the page footers say SPNS001I.

### TMS470R1A256 (SPNS100B)

- **Sectors** (p13): one 256K bank, 14 sectors: 8K ×4, 32K ×6, 8K ×4.
  OTP not mentioned.
- **Flash control:** Table 4 (p14), `0xFFE8_8000`.
- **SRAM:** 12K (Table 3, p12). **Below 32K.**
- **Keys:** "last 4 words of the first 8K sector" (p12): `0x1FF0`.
- **Other rows:** none stated.

### TMS470R1A288 (SPNS106B)

- **Sectors** (p18): as the VF288, including the unmapped
  `0x8000`–`0x3FFFF` gap. 2K OTP over sector 0.
- **Flash control:** Table 4 (p20), `0xFFE8_8000`.
- **SRAM:** 16K (RAM, p17; Figure 1 prints "61K", a typo). **Below 32K.**
- **Keys:** "last 4 words of the first 8K sector" (p18): `0x1FF0`.
- **Other rows:** MSM password "in the four words just before the flash
  protection keys" (p17): `0x1FE0`. JSM unlock code in OTP (no address
  given).

### TMS470R1B1M (SPNS109A)

- **Why not:** its banks are 512K, so the flash decodes 4 MB from address
  0 (SPNU213B §5.3) and RAM cannot be mapped at `0x00200000`. It needs the
  SRAM map moved to `0x00400000` or above.
- **Sectors:** "flash program and erase" table (p17). Bank 0: 8 × 64K at
  `0x00000`; bank 1: 8 × 64K at `0x80000`. 1M, 16 sectors. A 2K OTP sector
  overlays sector 0 (printed as `0x0000_007FF`, a typo for `0x07FF`).
- **Flash control:** Table 4 (p19), `0xFFE8_8000`.
- **SRAM:** 64K, one array, memory selects 2 and 3 (RAM, p15).
- **Keys:** "last 4 words of the first 64K sector" (p16): `0xFFF0`.
- **Other rows:** MSM password in "the four words just before the flash
  protection keys" (p15): `0xFFE0`. **Guarded** with the keys. JSM unlock
  code in OTP at `0x0000_01F8`.
