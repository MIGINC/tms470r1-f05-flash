#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Smoke-test the driver with no hardware, using OpenOCD's dummy adapter:
# registration, the dual-die bank declarations, the part argument, the
# untested-part warning, the unknown-part error, and psa_file against the
# host unit-test map. Run `make` in tests/ first (for build/psa_ff_map).
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$HERE")"
cd "$HERE"
OOCD="${OOCD:-$ROOT/build/install/bin/openocd}"

if [ ! -x "$OOCD" ]; then
	echo "FAIL: $OOCD not built; run ./build-openocd.sh"
	exit 1
fi

rc=0
fail() { echo "FAIL: $*"; rc=1; }

DUMMY=(-c "adapter driver dummy" -c "transport select jtag")
TWO_TAPS=(
	-c "jtag newtap d0 cpu -irlen 4 -expected-id 0"
	-c "jtag newtap d1 cpu -irlen 4 -expected-id 0"
	-c "target create d0.cpu arm7tdmi -chain-position d0.cpu -endian big"
	-c "target create d1.cpu arm7tdmi -chain-position d1.cpu -endian big"
)

# --- registration and the dual-die banks ----------------------------------
out=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" \
	-c "flash bank die0_b0 tms470r1f05 0x00000000 0x40000 0 0 d0.cpu" \
	-c "flash bank die0_b1 tms470r1f05 0x00040000 0x40000 0 0 d0.cpu tms470r1vf67a" \
	-c "flash bank die1_b0 tms470r1f05 0x00000000 0x40000 0 0 d1.cpu" \
	-c "flash bank die1_b1 tms470r1f05 0x00040000 0x40000 0 0 d1.cpu" \
	-c "flash banks" -c "shutdown" 2>&1)
echo "$out"
grep -qi "invalid command name" <<<"$out" && fail "driver not registered"
[ "$(grep -c '(tms470r1f05) at 0x' <<<"$out")" -eq 4 ] || fail "expected four tms470r1f05 banks"
grep -q "has not been bench-validated" <<<"$out" && fail "VF67A should not warn as untested"

# --- untested part ---------------------------------------------------------
out=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" \
	-c "flash bank b768 tms470r1f05 0x00080000 0x40000 0 0 d0.cpu tms470r1b768" \
	-c "flash banks" -c "shutdown" 2>&1)
grep -q "tms470r1b768 should work but has not been bench-validated" <<<"$out" \
	|| fail "no untested-part warning for tms470r1b768"
grep -q "0x00080000" <<<"$out" || fail "B768 bank 2 not declared"

# --- unknown part, and a base that is not a bank base ---------------------
out=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" \
	-c "flash bank bad tms470r1f05 0x00000000 0x40000 0 0 d0.cpu tms470r1vf288" \
	-c "shutdown" 2>&1)
grep -q "unknown part 'tms470r1vf288'" <<<"$out" || fail "unknown part not refused"
out=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" \
	-c "flash bank bad tms470r1f05 0x00010000 0x40000 0 0 d0.cpu" \
	-c "shutdown" 2>&1)
grep -q "is not a bank base" <<<"$out" || fail "bad base not refused"

# --- psa_file against the host map ----------------------------------------
# The command group registers with the first bank of the driver.
FF=$(mktemp)
head -c 524288 /dev/zero | tr '\0' '\377' > "$FF"
drv=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" \
	-c "flash bank b0 tms470r1f05 0x00000000 0x40000 0 0 d0.cpu" \
	-c "tms470r1f05 psa_file $FF" -c "shutdown" 2>&1 \
	| grep -oE '^(0x[0-9a-f]{8} ?)+$' | tail -1)
rm -f "$FF"
ref=$([ -x build/psa_ff_map ] && ./build/psa_ff_map)
echo "psa_file: $drv"
if [ -z "$ref" ]; then
	fail "build/psa_ff_map missing; run make in tests/"
elif [ "$drv" != "$ref" ]; then
	fail "psa_file disagrees with the host map"
	echo "      driver: $drv"
	echo "      tests:  $ref"
else
	echo "ok: psa_file matches the host unit-test map"
fi

# --- live-DCC commands (patches/0002; skip with DCC=0 to match the build) ---
if [ "${DCC:-1}" != 0 ]; then
	out=$("$OOCD" "${DUMMY[@]}" "${TWO_TAPS[@]}" -c "help arm7_9" -c "shutdown" 2>&1)
	for c in dcc_status dcc_write dcc_read; do
		grep -q "arm7_9 $c" <<<"$out" || fail "arm7_9 $c not registered"
	done
	echo "ok: arm7_9 dcc_status/dcc_write/dcc_read registered"
fi

[ $rc -eq 0 ] && echo "PASS: dummy-adapter smoke test"
exit $rc
