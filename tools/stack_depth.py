#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Worst-case stack depth of the stub, from an armdis listing.

The stub's stack is only F05_STACK_BYTES (stub/f05_abi.h) and sits just
above the staging buffer, so an overflow corrupts data silently. This sums
each function's STMFD pushes and SUB sp adjustments along the deepest BL
call chain from stub_main, and fails if it exceeds the limit.

usage: armdis stub.out | stack_depth.py <limit-bytes>
"""
import re
import sys

SKIP = ("$", "psa_next", "zero_bss", "stub_done", "__")


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    limit = int(argv[1], 0)
    fn, frame, calls = None, {}, {}
    for line in sys.stdin:
        m = re.match(r"^[0-9a-f]+: +([A-Za-z_]\w*):$", line.strip())
        if m:
            if not m.group(1).startswith(SKIP):
                fn = m.group(1)
                frame.setdefault(fn, 0)
                calls.setdefault(fn, set())
            continue
        if fn is None:
            continue
        m = re.search(r"STMFD\s+R13!, \{([^}]*)\}", line)
        if m:
            frame[fn] += 4 * len(m.group(1).split(","))
        m = re.search(r"SUB\s+R13, R13, #(\d+)", line)
        if m:
            frame[fn] += int(m.group(1))
        m = re.search(r"\bBL\s+(\w+)", line)
        if m:
            calls[fn].add(m.group(1))

    def depth(f, seen=()):
        if f in seen:
            raise SystemExit("recursion through %s: depth unbounded" % f)
        sub = [depth(c, seen + (f,)) for c in calls.get(f, ())]
        return frame.get(f, 0) + max(sub + [0])

    if "stub_main" not in frame:
        raise SystemExit("stub_main not found in the listing")
    d = depth("stub_main")
    print("stub stack: %d of %d bytes" % (d, limit))
    return 0 if d <= limit else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
