# Adding a part

Three stages: a table entry from the datasheet, a read-only bench check,
then a destructive one. Only the last makes a part `validated`; until
then the driver warns. Use only the sources allowed by
[`provenance.md`](provenance.md).

## 1. Can the part host the stub?

The stub needs (`stub/f05_abi.h`):

- 32 KB of SRAM that can be mapped at `0x00200000`;
- `0x00200000` outside the flash decode space, which is eight times the
  largest bank (SPNU213B §5.3).

If not, note it in [`parts.md`](parts.md) and stop. A smaller SRAM map is
an ABI change.

## 2. Table entry

Record each fact with its page in `docs/parts.md`, then add an entry to
`f05_parts[]` in `src/tms470r1f05_layout.c`:

| Field | From the datasheet |
|---|---|
| `sectors[]` | Flash sector table: base, length, bank, index in bank. No OTP sector. |
| `fm_base`, `mpu_base` | Flash control and MPU registers in the memory map. |
| `sram_len` | The RAM section. |
| `key_row`, `guard[]` | The protection keys paragraph. If the text and the sector table disagree, guard both candidate rows until step 3 settles it. Guard any other password row too. |
| `gcr_n_div`, `validated` | `false` for now. |
| `source` | A citation for every field. |

Run `make -C tests check`; `test_parts` checks every entry. Add a config
under `configs/target/` with the part name on each `flash bank` line.

## 3. Read-only check

Nothing here erases. First take a full `dump_image` backup, twice, and
compare.

| Step | Do | Pass |
|---|---|---|
| B1-02 | `flash probe` each bank | Sizes match the datasheet. |
| B1-03 | `tms470r1f05 ping <bank>` | `R_OK`: memory map and stub work. |
| B1-05 | `flash read_bank` against `dump_image` | Identical. **The main gate.** |
| B1-06 | `tms470r1f05 keymatch <bank> <address>` per candidate key row, after a match that must fail (all-zero keys) | The row that sets PROTL2DIS is the key row. Drop the other guard. |
| B1-07 | `psa <bank> 0 <mode>`, modes 0, 1, 2, against `psa_file` of the backup | Equal on every sector. |
| B1-10 | Measure SYSCLK as flash operations will see it | ≤ 24 MHz (SPNU213B §3.2.1). **No erase before this passes.** |

**B1-10.** `tms470r1f05 clock <bank> - <n>` spins a loop `n` times in the
stub; SYSCLK = 4 × Δn / Δt between two runs. If the firmware runs faster
than 24 MHz, find the divider: on the VF67A, GCR_N bits 1:0 divide by
1, 2, 4, 8 (`clock <bank> <value> <n>` writes GCR_N first). If the new
part measures the same, set `gcr_n_div = true`. If not, it needs its own
clock handling; do not assume.

If the chip seems to restart, read SYSESR for the cause.

## 4. Destructive check

On a unit you can afford to lose, counting erases:

1. **One sector.** Erase a sector you can restore. It must read `0xFF`
   in modes 0, 1 and 2, **every other sector must be unchanged in all
   three modes**, and it must program back margin-clean. If this fails,
   stop: the documented commands are not enough on that part.
2. **Every sector,** sector 0 included, erased and programmed; an image
   with key words is clamped; the unit still boots.
3. **A whole image** with `flash write_image erase`: byte compare, PSA
   in modes 0, 1, 2, `validate` on every sector, and the unit boots.

Then set `validated = true`, add your results to
[`bench.md`](bench.md), and update `parts.md` and the README table.
