#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate src/tms470r1f05_stub.inc from the armcl-built stub ELF.

Parses ELF32 big-endian program headers with the standard library only.

Usage:
    gen_stub_inc.py [--compiler REV] [--abi-header f05_abi.h]
                    <stub.out> [output.inc | -]
"""
import argparse
import re
import hashlib
import struct
import sys

EI_NIDENT = 16
ELFCLASS32 = 1
ELFDATA2MSB = 2
ET_EXEC = 2
EM_ARM = 40
PT_LOAD = 1


def parse_elf32_be(blob):
    """Return (entry, load_addr, image_bytes) for a single-segment ELF32-BE."""
    if blob[:4] != b"\x7fELF":
        raise SystemExit("not an ELF file")
    if blob[4] != ELFCLASS32:
        raise SystemExit("not ELF32")
    if blob[5] != ELFDATA2MSB:
        raise SystemExit("not big-endian — the TMS470R1 target is BE")

    (e_type, e_machine, _ver, e_entry, e_phoff, _shoff, _flags,
     _ehsize, e_phentsize, e_phnum) = struct.unpack_from(
        ">HHIIIIIHHH", blob, EI_NIDENT)

    if e_type != ET_EXEC:
        raise SystemExit("not an executable ELF (e_type=%d)" % e_type)
    if e_machine != EM_ARM:
        raise SystemExit("not an ARM ELF (e_machine=%d)" % e_machine)

    segs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, _vaddr, p_paddr, p_filesz, p_memsz, _fl, _al = \
            struct.unpack_from(">IIIIIIII", blob, off)
        if p_type == PT_LOAD and p_memsz:
            segs.append((p_paddr, p_offset, p_filesz, p_memsz))

    if not segs:
        raise SystemExit("no PT_LOAD segments")

    segs.sort()
    load = segs[0][0]
    end = max(p + m for p, _o, _f, m in segs)
    image = bytearray(b"\x00" * (end - load))
    for p_paddr, p_offset, p_filesz, _p_memsz in segs:
        at = p_paddr - load
        image[at:at + p_filesz] = blob[p_offset:p_offset + p_filesz]

    return e_entry, load, bytes(image)


def abi_version(path):
    m = re.search(r"#define\s+F05_ABI_VERSION\s+(\d+)u?", open(path).read())
    if not m:
        raise SystemExit("F05_ABI_VERSION not found in %s" % path)
    return int(m.group(1))


def render(entry, load, image, sha, compiler, abi):
    lines = []
    a = lines.append
    a("/* SPDX-License-Identifier: GPL-2.0-or-later */")
    a("/*")
    a(" * GENERATED FILE, DO NOT EDIT.")
    a(" *")
    a(" * Produced by tools/gen_stub_inc.py from the F05 stub ELF built by")
    a(" * stub/build-armcl.sh. Regenerate with:")
    a(" *")
    a(" *     ARMCL_ROOT=... stub/build-armcl.sh")
    a(" *")
    a(" * The ELF is not in the repository; this header is the artifact of")
    a(" * record. Stub source is in stub/.")
    a(" *")
    if compiler:
        a(" # F05_STUB_COMPILER %s" % compiler)
    a(" # F05_STUB_SHA256 %s  (of the loaded image, not the ELF)" % sha)
    a(" */")
    a("")
    if abi is not None:
        a("#define F05_STUB_ABI        %du" % abi)
    a("#define F05_STUB_IMAGE_LEN  %d" % len(image))
    a("#define F05_STUB_LOAD       0x%08X" % load)
    a("#define F05_STUB_ENTRY      0x%08X" % entry)
    a("")
    a("static const uint8_t f05_stub_image[] = {")
    for i in range(0, len(image), 12):
        row = ", ".join("0x%02X" % b for b in image[i:i + 12])
        a("\t%s," % row)
    a("};")
    a("")
    return "\n".join(lines)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--compiler", help="compiler identification to record")
    ap.add_argument("--abi-header", help="f05_abi.h to take F05_ABI_VERSION from")
    ap.add_argument("elf")
    ap.add_argument("out", nargs="?", default="-")
    args = ap.parse_args(argv[1:])

    blob = open(args.elf, "rb").read()
    entry, load, image = parse_elf32_be(blob)
    abi = abi_version(args.abi_header) if args.abi_header else None
    text = render(entry, load, image, hashlib.sha256(image).hexdigest(),
                  args.compiler, abi)

    if args.out == "-":
        sys.stdout.write(text)
    else:
        open(args.out, "w").write(text)
        print("wrote %s: %d bytes, load 0x%08X, entry 0x%08X, sha256 %s"
              % (args.out, len(image), load, entry,
                 hashlib.sha256(image).hexdigest()))


if __name__ == "__main__":
    main(sys.argv)
