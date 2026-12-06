# Bench record

What was measured on real silicon, in brief. Code comments cite these
step IDs (`/* bench B1-10 */`) wherever the public documents leave
something unspecified. The full session logs hold firmware, so they are
not published.

**Units** (2026-12-06): a single-die TMS470R1VF67A board ("junker") and a
two-die TMS470R1VF67A unit ("production"), IDCODE `0x3100e02f`, through an
Olimex ARM-USB-OCD-H. OpenOCD `2741efc6` plus this driver; stub image
SHA-256 `ee22bd99…68dcb839`.

**Result:** every phase passes. Both dies of the production unit were
erased and reprogrammed from backup, are margin-clean, and run their
firmware.

## B1: read-only (junker, then both production dies)

| ID | Finding |
|---|---|
| B1-01 to B1-03 | TAP, `flash probe` and `ping` work on every bank. |
| B1-04 | Word offset `0x0010` of the flash control block holds both FMDTR (bits 3:0) and FMBRDY.BANKRDY (bit 5). FMTCR reads `0x03C0` before and after a margin read, so writing `0x03C0` on exit leaves it as found. Margin operations leave FMMAC2's bank changed; the stub restores it. |
| B1-05 | `flash read_bank` equals a plain JTAG `dump_image`, byte for byte. |
| B1-06 | The VF67A key row is at `0x3FF0`: a key match there sets FMBBUSY.PROTL2DIS, with either bank selected. A match at `0x1FF0` does not, and `0x1FF0` holds ordinary data. CPU reads of the key row return bus noise until a match has passed. |
| B1-07 | Hardware PSA, software PSA and FMREGOPT-margin PSA agree with the host's `psa_file` on every sector in read modes 0, 1 and 2 (27 of 27 runs per die). With pipeline mode on (ENPIPE = 1), one word read stale after a margin operation; never with ENPIPE clear. The stub clears ENPIPE for every array operation and restores it. |
| B1-09 | `flash erase_check` reports the right first non-blank word on every sector. Firmware maps flash bank 1 on memory select 1; widening select 0 over it reset the chip (SYSESR ILLMAP), so the driver disables select 1 first. |
| B1-10 | **SYSCLK.** The firmware runs at 60 MHz. GCR_N (`0xFFFF_FFCC`) values `0x60`/`0x61`/`0x62`/`0x63` measured 60/30/15/7.5 MHz by timing a spin loop: bits 1:0 divide SYSCLK by 1, 2, 4, 8. The RTI counter confirms it independently. Writes take effect from the stub and over JTAG. The driver divides by 4 around every stub run, giving 15 MHz, within the 24 MHz limit of SPNU213B §3.2.1. |

## B2: first erase (junker)

| ID | Finding |
|---|---|
| B2-03 | A bare command-state-machine erase (SPNU213B §3.3.3) followed by validate sector (§3.3.7; second write cycle data `0xFFFF` at an address in the sector) returns FMMSTAT `0x0000` in 1.7 s for a 64K sector. |
| B2-04 to B2-07 | The sector reads `0xFF` in modes 0, 1 and 2. Every other sector is unchanged in all three modes (no depletion). It programs back margin-clean, and the chip equals its backup. |

Driver defects found here, all in how the core is driven over JTAG
("bench B2" in comments):

- A stack pointer written through OpenOCD's register cache did not reach
  the core. `start.asm` sets CPSR and SP itself.
- A core released at an arbitrary PC ran on through SRAM. The driver
  software-resets the chip (SYSECR) from SRAM code at shutdown; a reset
  issued as a JTAG write left the debug logic asserting a halt.
- After about 800 JTAG system-speed accesses with no resume (a 48 KB
  read), the next multi-word write hung or landed at a stale address.
  Cause unknown. Bulk writes are preceded by a stub PING and read back.
- The completion watchpoint, left armed between operations, misdirected
  JTAG writes. It is armed for one operation at a time.
- OpenOCD's default halt arms a comparator that could stay armed after
  the session. The configs use `arm7_9 dbgrq enable`.

## B3: coverage (junker)

| ID | Finding |
|---|---|
| B3-01, B3-02 | Every sector erased, programmed and verified, one at a time and as a batch of ten (7.5 s). The key-row clamp counts only the words it changes. |
| B3-03 | Programming a 0 bit to 1 returns `R_INVDAT` with the address; the word is unchanged. |
| B3-04 to B3-06 | An image with non-blank key words is clamped to `0xFF` with a warning. `keys_allow` with words that differ from the image is refused before anything is erased. The opt-in is cleared by one write or a reset. |
| B3-08 | Real keys written, kept across a power cycle (the part is locked: blank keys fail), unlocked with `unlock_keys`, and erased back to blank. Once a match has passed, the module stays unlocked for the session even if the stored keys change (SPNU213B §3.4.2), so the stub matches only when PROTL2DIS is clear. |
| B3-09 | Synthetic patterns give the signatures pinned in `tests/test_psa.c`, in modes 0, 1 and 2. |

## B4: interrupted erase (production, die 1, a blank 64K sector)

Seven erases, four of them stopped by a chip reset at 200, 1000, 1250 and
1350 ms. None left depleted bits that validate sector reported, none
disturbed the other sectors of the bank or the other die in any read
mode, and an ordinary erase recovered each one.

What the interrupts left shows the erase's shape: the module first
programs the sector to `0x00` from its base upward (about 68 µs per word,
done at about 1.15 s), then erases (reads `0xFF` in both margin modes by
1.25 s, finished by 1.5 s).

No interrupt landed in the roughly 100 ms between those two, and this is
one sector on one die. The driver validates after every erase and has no
compaction.

## B5: whole image (production, both dies)

Each die erased and reprogrammed from its backup with `flash write_image
erase` in about 58 s. Afterwards the JTAG dump equals the backup, PSA in
modes 0, 1 and 2 by all three methods equals the backup, margin dumps in
modes 1 and 2 equal the backup, validate passes on all 14 sectors, and
both dies run their firmware.

One incident: a die left halted while the other was reset had its bus
wedged until a power cycle, and a die reset alone did not reach its
application. The two-die config now resets both dies together at
shutdown ("bench B5" in comments).

## B6: cross-check

An older, independent tool's margin signatures agree with this driver's
on every sector of both dies, once that tool also runs at 15 MHz. At
60 MHz its margin reads were unstable.

## Erase counts

Junker: sector 13 four erases, sector 0 three, the rest one or two.
Production: every sector once, plus eight on die 1 sector 13. The
datasheet's figure is 500 write/erase cycles (SPNS004I).
