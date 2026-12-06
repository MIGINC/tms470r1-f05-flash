#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Write a deterministic test pattern for PSA fixtures and bench programming.

The pattern is xorshift32 (Marsaglia 2003, shifts 13/17/5) from a fixed seed,
emitted as big-endian 32-bit words. It contains no device content, so it can
be committed, regenerated anywhere, and programmed onto a sacrificial sector
to measure the hardware PSA against.

usage: gen_pattern.py <seed-hex> <length-bytes> <out-file>
"""
import struct
import sys


def pattern(seed, nbytes):
    if seed == 0:
        raise ValueError("xorshift32 seed must be non-zero")
    if nbytes % 4:
        raise ValueError("length must be a multiple of 4")
    x = seed & 0xFFFFFFFF
    out = bytearray()
    for _ in range(nbytes // 4):
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        out += struct.pack(">I", x)
    return bytes(out)


def main(argv):
    if len(argv) != 4:
        sys.stderr.write(__doc__)
        return 2
    seed = int(argv[1], 16)
    n = int(argv[2], 0)
    with open(argv[3], "wb") as f:
        f.write(pattern(seed, n))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
