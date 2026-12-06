#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Every MMIO write must cite its source (docs/provenance.md).

Checks every F05_WR16( / F05_WR32( call in stub/*.c and every f05_wr32( /
f05_wr16( call in src/tms470r1f05.c. The line with the call, or the block of
comment-only lines directly above it, must carry a comment of the form

    /* SPNU213B §3.3.1(2) */      document: literature number and section
    /* SPNS004I Table 3 */        document: literature number and table
    /* bench B1-04 */             bench record step ID

In stub/*.asm every store (STR*) must carry, on its own line, a `;` comment
with such a citation, or the word RAM for a store that is not MMIO. Every
bench step ID cited in those files must appear in docs/bench.md.

Exits non-zero and lists offenders. `--self-test` checks the checker.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

WRITE = re.compile(r"\b(F05_WR(16|32)|f05_wr(16|32))\s*\(")
DEFINE = re.compile(r"^\s*#\s*define\b")
DEFN = re.compile(r"^\s*static\s+\w+\s+f05_wr(16|32)\s*\(")  # the helper itself
CITE = re.compile(
    r"/\*.*?(\bSP[NA][AUS]\d{3}[A-Z]?\b\s*(§|Table|App\.|Appendix|Fig)"
    r"|\bbench\s+B\d+[a-z]?-\d+)")
ASM_STORE = re.compile(r"^\s+STR\w*\s")
ASM_CITE = re.compile(
    r";.*(\bSP[NA][AUS]\d{3}[A-Z]?\b\s*(§|Table|App\.|Appendix|Fig)"
    r"|\bbench\s+B\d+[a-z]?-\d+|\bRAM\b)")
BENCH_ID = re.compile(r"\bbench\s+(B\d+[a-z]?-\d+)")


def asm_offenders(lines):
    return [(i + 1, l.rstrip()) for i, l in enumerate(lines)
            if ASM_STORE.match(l) and not ASM_CITE.search(l)]


def missing_bench_ids(files):
    """Bench step IDs cited in `files` that docs/bench.md does not contain."""
    records = (ROOT / "docs" / "bench.md").read_text()
    cited = set()
    for f in files:
        cited.update(BENCH_ID.findall(f.read_text()))
    return sorted(i for i in cited if not re.search(r"\b%s\b" % i, records))


def is_comment(line):
    t = line.strip()
    return t.startswith(("/*", "*"))


def comment_above(lines, i):
    """The contiguous block of comment-only lines directly above line i,
    joined. Each comment line is normalised to start with '/*' so that a
    citation on a continuation line still matches CITE."""
    block = []
    j = i - 1
    while j >= 0 and is_comment(lines[j]):
        t = lines[j].strip().lstrip("/*").strip()
        block.append("/* " + t)
        j -= 1
    return "\n".join(reversed(block))


def offenders(lines):
    bad = []
    for i, line in enumerate(lines):
        code = line.split("//", 1)[0]
        if not WRITE.search(code) or DEFINE.match(code) or DEFN.match(code):
            continue
        if CITE.search(line) or CITE.search(comment_above(lines, i)):
            continue
        bad.append((i + 1, line.rstrip()))
    return bad


def targets():
    files = sorted((ROOT / "stub").glob("*.c"))
    drv = ROOT / "src" / "tms470r1f05.c"
    if drv.exists():
        files.append(drv)
    return files


def self_test():
    sample = """\
F05_WR16(a, 1);                        /* SPNU213B §3.3.1(2) */
/* SPNU189H §9.22 */
F05_WR32(b, 2);
f05_wr32(t, c, 3);  /* bench B1-04 */
F05_WR16(d, 4);                        /* SPNS004I Table 3 */
F05_WR16(e, 5);                        /* no citation here */
F05_WR16(f, 6);
#define F05_WR16(a, v) (*(a) = (v))
x = F05_RD16(g);
f05_wr32(t, h, 7);  /* bench B2b-01 */
f05_wr32(t, i, 8);  /* see the bench */
	/* SPNU213B §4.12: select the bank */
	F05_WR16(j, 9);
	/* SPNU213B §4.3 ENPIPE = 0: command writes
	 * need standard read mode. */
	F05_WR32(k, 10);
static int f05_wr32(struct target *t, uint32_t a, uint32_t v)
	/* a comment without a source,
	 * spanning lines */
	F05_WR32(l, 11);
""".splitlines()
    got = [n for n, _ in offenders(sample)]
    want = [6, 7, 11, 20]
    if got != want:
        print("self-test FAILED: offenders %r, expected %r" % (got, want))
        return 1
    asm = """\
	STR	r4, [r3, #0x10]		; SPNU189H §9.23: PSADIS = 0
	STRLO	r2, [r0], #4		; RAM (.bss)
	STR	r0, [r3]		; the seed
	STR	r1, [r3]
	LDR	r0, [r3]
	STMFD	sp!, {r4, r5}
""".splitlines()
    got = [n for n, _ in asm_offenders(asm)]
    if got != [3, 4]:
        print("self-test FAILED: asm offenders %r, expected [3, 4]" % got)
        return 1
    print("self-test ok")
    return 0


def main(argv):
    if "--self-test" in argv:
        return self_test()
    total = 0
    for f in targets():
        for n, line in offenders(f.read_text().splitlines()):
            print("%s:%d: MMIO write without citation: %s"
                  % (f.relative_to(ROOT), n, line.strip()))
            total += 1
    asm = sorted((ROOT / "stub").glob("*.asm"))
    for f in asm:
        for n, line in asm_offenders(f.read_text().splitlines()):
            print("%s:%d: store without citation: %s"
                  % (f.relative_to(ROOT), n, line.strip()))
            total += 1
    for i in missing_bench_ids(targets() + asm):
        print("bench step %s is cited but is not in docs/bench.md" % i)
        total += 1
    if total:
        print("%d citation problem(s)" % total)
        return 1
    print("citations ok (%d file(s))" % (len(targets()) + len(asm)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
