#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Checks the checked-in stub .inc against its generator and the ELF."""
import hashlib
import pathlib
import re
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
INC = ROOT / "src" / "tms470r1f05_stub.inc"
GEN = ROOT / "tools" / "gen_stub_inc.py"

ABI = ROOT / "stub" / "f05_abi.h"
ELF_CANDIDATES = [ROOT / "stub" / "build" / "stub.out"]

failures = []


def check(cond, msg):
    if not cond:
        failures.append(msg)


def parse_inc(text):
    """Pull the constants and the byte array out of the generated header."""
    consts = {}
    for name in ("F05_STUB_ABI", "F05_STUB_IMAGE_LEN", "F05_STUB_LOAD", "F05_STUB_ENTRY"):
        m = re.search(r"#define\s+%s\s+(0x[0-9A-Fa-f]+|\d+)u?" % name, text)
        if not m:
            raise AssertionError("missing #define %s" % name)
        consts[name] = int(m.group(1), 0)
    m = re.search(r"#\s*F05_STUB_SHA256\s+([0-9a-f]{64})", text)
    consts["sha256"] = m.group(1) if m else None
    m = re.search(r"#\s*F05_STUB_COMPILER\s+(.+)", text)
    consts["compiler"] = m.group(1).strip() if m else None
    body = text.split("f05_stub_image[]", 1)[1]
    body = body.split("{", 1)[1].split("}", 1)[0]
    data = bytes(int(b, 0) for b in re.findall(r"0x[0-9A-Fa-f]{2}", body))
    return consts, data


def main():
    check(INC.exists(), "generated %s is missing — run gen_stub_inc.py" % INC.name)
    if failures:
        return report()

    consts, data = parse_inc(INC.read_text())

    check(len(data) == consts["F05_STUB_IMAGE_LEN"],
          "array length %d != F05_STUB_IMAGE_LEN %d"
          % (len(data), consts["F05_STUB_IMAGE_LEN"]))
    check(consts["F05_STUB_LOAD"] == 0x00200040,
          "load address 0x%08X != 0x00200040 (stub.cmd STUB origin)"
          % consts["F05_STUB_LOAD"])
    lo, hi = consts["F05_STUB_LOAD"], consts["F05_STUB_LOAD"] + len(data)
    check(lo <= consts["F05_STUB_ENTRY"] < hi,
          "entry 0x%08X outside the loaded image [0x%08X,0x%08X)"
          % (consts["F05_STUB_ENTRY"], lo, hi))
    check(consts["F05_STUB_ENTRY"] % 4 == 0,
          "entry 0x%08X is not word aligned (ARM mode required)"
          % consts["F05_STUB_ENTRY"])
    check(hi <= 0x00202040,
          "image overruns the mailbox at 0x00202040 (ends 0x%08X)" % hi)

    abi = int(re.search(r"#define\s+F05_ABI_VERSION\s+(\d+)u?", ABI.read_text()).group(1))
    check(consts["F05_STUB_ABI"] == abi,
          "F05_STUB_ABI %d != F05_ABI_VERSION %d in f05_abi.h" % (consts["F05_STUB_ABI"], abi))
    check(consts["compiler"] is not None, "no F05_STUB_COMPILER line recorded")
    check(consts["sha256"] == hashlib.sha256(data).hexdigest(),
          "recorded F05_STUB_SHA256 does not match the image bytes")

    # If an ELF is present, regeneration must be byte-identical (idempotent)
    # and the recorded hash must match that ELF.
    elf = next((p for p in ELF_CANDIDATES if p.exists()), None)
    if elf is None:
        print("note: no stub/build/stub.out present, skipped regeneration check")
    else:
        out = subprocess.run([sys.executable, str(GEN), "--compiler", consts["compiler"] or "",
                              "--abi-header", str(ABI), str(elf), "-"],
                             capture_output=True, text=True, check=True).stdout
        check(out == INC.read_text(),
              "regenerating from %s does not reproduce the checked-in .inc" % elf)
    # The ELF carries build-time temp names, so it differs build to build;
    # the hash is over the loaded image, which must not.

    return report()


def report():
    for f in failures:
        print("FAIL: %s" % f)
    print("%d checks failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
