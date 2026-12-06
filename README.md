# tms470r1-f05-flash

An OpenOCD flash driver for TI TMS470R1 microcontrollers with the F05
flash module. Erase, program, verify and margin-check over JTAG.

Written from TI's public documents and bench measurements only; no TI
flash API code. See [`docs/provenance.md`](docs/provenance.md).

| Part | Status |
|---|---|
| TMS470R1VF67A, one die or the two-die package | **validated** ([`docs/bench.md`](docs/bench.md)) |
| TMS470R1B768 | should work, untested |
| VF288, VF688, VF689, A256, A288, B1M | not supported ([`docs/parts.md`](docs/parts.md)) |

## Build

```bash
sudo apt install build-essential automake libtool pkg-config \
    libusb-1.0-0-dev libftdi1-dev libhidapi-dev libjim-dev texinfo
./build-openocd.sh        # pinned upstream OpenOCD + this driver -> build/install/
```

No ARM compiler is needed: the target stub is checked in as a blob.
(`stub/build-armcl.sh` rebuilds it with TI ARM CGT 20.2.7.)

## Flash

```bash
build/install/bin/openocd -f configs/adapter/olimex-arm-usb-ocd-h.cfg \
    -f configs/target/tms470r1vf67a.cfg -c init
```

Then, over telnet (port 4444) or as `-c` commands:

```
halt_both
flash read_bank 0 backup_b0.bin                ;# back up both banks first
flash read_bank 1 backup_b1.bin
flash write_image erase firmware.bin 0x0 bin   ;# erase + program + verify
shutdown                                       ;# resets the chip; firmware starts
```

A whole 512K die takes about a minute. For the two-die package use
`tms470r1vf67a-dual.cfg`: banks 0–1 are die 0, banks 2–3 are die 1, and
`targets tms470_1.cpu` selects die 1 for `write_image`. For another
part, put its name at the end of each `flash bank` line
(`... $_TARGETNAME tms470r1b768`).

## Before you flash

- **Protection keys.** Four words in sector 0 (`0x3FF0` on the VF67A)
  are the password for every later erase and program. So that an image
  cannot lock you out, the driver writes that row as `0xFF` (keys stay
  blank) and warns. To set keys on purpose: `tms470r1f05 keys_allow`.
  For a part that already has keys: `tms470r1f05 unlock_keys`.
- **No SRST on these boards**, so `reset halt` and OpenOCD's `program`
  do not work. Use `halt_both` and `flash write_image erase`.
- **Two-die package:** the dies share `/RESET`. Always `halt_both`, and
  never reset one die alone. The config resets both at `shutdown`; if
  you only halted and did not flash, run `resume_both`.
- **Do not interrupt an erase.** A reset mid-erase can leave over-erased
  bits. The driver checks for them after every erase but cannot repair
  them. (Four deliberate interruptions on the bench all recovered with
  a normal erase.)
- **Erase budget:** 500 cycles per sector (SPNS004I).
- **Clock:** flash commands need SYSCLK ≤ 24 MHz. The driver handles
  this on the VF67A. On an untested part it warns and it is up to you.

## Extra commands

Prefix `tms470r1f05`; `<bank>` is the OpenOCD bank number.

| Command | Purpose |
|---|---|
| `ping <bank>` | Is the stub alive? |
| `psa <bank> [seed] [mode]` | Per-sector signature of the die. Mode 0 normal, 1 and 2 read-margin. Equal in all three modes = margin-clean. |
| `psa_file <file>` | The same signatures from an image file, on the host. |
| `psa_range`, `margin_dump` | Signature or dump of one range in a read mode. |
| `validate <bank> <sector>` | Check a sector for over-erased bits. |
| `keys_allow <bank> <k0..k3> <file>` | Let the next write program the key row, if the image holds exactly these keys. |
| `unlock_keys <bank> [k0..k3]` | Show or set the keys used to unlock the part. |
| `keymatch`, `fmregs`, `clock` | Diagnostics. |

`configs/tms470r1f05_smart.tcl` adds `fs_smart_program <bank> <image>`:
it compares signatures and reflashes only the sectors that differ.
`help tms470r1f05` lists everything.

## Live DCC while the core runs

The build also adds three `arm7_9` commands that use the ARM7TDMI debug
comms channel (DCC). They work while the core runs, so no halt is
needed. (`DCC=0 ./build-openocd.sh` leaves them out.)

| Command | Purpose |
|---|---|
| `arm7_9 dcc_status` | Read the DCC control register (bit 0: a host word is waiting, bit 1: a target word is waiting). |
| `arm7_9 dcc_write <word>...` | Send words. Waits up to 500 ms for the core to take each one. |
| `arm7_9 dcc_read [max]` | Read up to `max` (default 64) waiting target words. Returns a Tcl list. |

The firmware must poll CP14 from its main loop.
[`examples/dcc/dcc_cp14.asm`](examples/dcc/dcc_cp14.asm) has the three
accessors. A minimal echo loop:

```c
if (dcc_ctrl() & 1) {            /* host word waiting */
    unsigned w = dcc_rd();
    while (dcc_ctrl() & 2) {}    /* last reply not read yet */
    dcc_wr(w);
}
```

- Keep `target_request debugmsgs` disabled. Its poll consumes the
  target's words.
- Measured on a VF67A at 1 MHz TCK: about 650 words/s in each direction.
  The limit is one JTAG round trip per word.
- Upstream's `embeddedice_handshake()` is not used. It reads the data
  register, not the control register. If the core is also sending, it
  consumes the core's word and reads that word's bit 0 as "R". The
  patch polls the control register instead.

## More

- [`docs/bench.md`](docs/bench.md): what was measured on silicon.
- [`docs/adding-a-part.md`](docs/adding-a-part.md): supporting another F05 part.
- `make -C tests check && tests/smoke_dummy.sh`: host tests, no hardware.

Licence: `GPL-2.0-or-later`, see [`COPYING`](COPYING).
