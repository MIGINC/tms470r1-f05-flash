# Provenance

This repository holds an OpenOCD flash driver and a target-side flash stub for
the TI TMS470R1 F05 flash module. Everything in it is original work, licensed
`GPL-2.0-or-later`. This file says what the code may be written from, what it
may not be written from, and how a reader can check each register access.

## Allowed inputs

| Source | Literature no. | Used for |
|---|---|---|
| TMS470R1x F05 Flash Reference Guide | SPNU213B | Command state machine (CSM) commands, control registers, protection keys, power modes, wait states |
| Using Read Margin Modes in TMS470 F05 Flash Microcontrollers (Rev. A) | SPNA091A | Read-margin procedure; `FMTCR` and `FMDTR` |
| TMS470R1VF67A datasheet | SPNS004I | Sector map, flash control base, flash timings, key location |
| Other TMS470R1 datasheets that name the F05 module | per part, see `docs/parts.md` | Sector maps, memory maps, key locations of untested parts |
| TMS470R1x System Module Reference Guide | SPNU189H | GLBCTRL, memory selectors, clocks, watchdog, PSA |
| F021 Flash API Reference Guide | SPNU501H | PSA (MISR) polynomial, Appendix D |
| Bench records | — | `docs/bench.md` in this repository: anything the documents leave unspecified |

All TI documents are public. They are cited by literature number and section.
TI PDFs are never committed.

## Forbidden inputs

None of these enter the repository, and no code here was written from them:

- **TI F05 flash API sources and headers**, in any version, and any code
  compiled or adapted from them.
- **Vendor flash-programming packs** for these parts (for example the flash
  algorithms shipped with commercial IDEs).
- **OEM material:** third-party headers, and disassembly of OEM bootloaders or
  application firmware.
- **Any earlier stub's source or register values** where those came from the
  above.

## Citation rule

Every MMIO write in `stub/`, and every MMIO write in the driver's target
bring-up, has a comment that cites its source in one of two forms:

```c
/* SPNU213B §3.3.1(2) */
/* bench B1-04 */
```

A document citation names the literature number and section. A bench citation
names a step ID in `docs/bench.md`. A write with no citation fails
review. `tests/lint_citations.py` checks this mechanically for the write
macros in `stub/*.c`, the driver's `f05_wr32`, and the stores in
`stub/*.asm`, and checks that every cited bench step exists in `docs/bench.md`.
It cannot see one write: the software reset in the driver's `release`,
which is four machine-code words run from SRAM. That one is cited in its
comment and was checked by hand.

## What this is not

This is **not a formal clean-room implementation.** The people and tools that
wrote it have, at other times, read the TI F05 API. The safeguards are:

- the citation trail above, which ties each register access to a public
  document or a recorded bench measurement;
- the rule that the stub is written fresh from those sources, never adapted
  file by file from earlier code.

One case is named here because it is the closest call. The SYSCLK
divider in GCR_N (bench B1-10) was already known to the authors from
earlier work that included disassembly of OEM firmware. The register is
documented (SPNU189H §9.24, at the SYSTEM base of SPNS004I Table 4), but
its "PLL specific" bits are not. Their meaning was re-derived on the
bench: all four values of bits 1:0 were written and SYSCLK measured. The
code cites that measurement and nothing else.

If this driver is ever submitted upstream, revisit this. The options would be a
two-person clean room for the stub, or asking TI. This file is not legal
advice.

## Review

Twice, before the first hardware use and again on the release tree, a
reviewer given only this repository and the public documents checked
every register write against its citation. Neither pass found a wrong
address, bit position, value or access width. The findings (command
setup order, the clock precondition, a part whose flash decode covered
the SRAM address, and several citations that claimed more than their
source said) were fixed. Two things cannot be checked from the
repository: the raw bench logs, which hold firmware, and whether the
margin modes shift the read reference, since every cell measured read
the same in all three modes. The TMS470R1B768 entry rests on its
datasheet alone.
