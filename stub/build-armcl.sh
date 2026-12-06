#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the F05 stub with TI ARM CGT (armcl 20.2.7) and regenerate
# src/tms470r1f05_stub.inc.
#
#   ARMCL_ROOT=/path/to/ti-cgt-arm_20.2.7.LTS stub/build-armcl.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"

if [ -z "${ARMCL_ROOT:-}" ]; then
	echo "error: set ARMCL_ROOT to the TI ARM CGT install (the directory" >&2
	echo "       containing bin/armcl), e.g. ti-cgt-arm_20.2.7.LTS" >&2
	exit 1
fi
CL="$ARMCL_ROOT/bin/armcl"
if [ ! -x "$CL" ]; then
	echo "error: $CL not found or not executable" >&2
	exit 1
fi

REV="$("$CL" --compiler_revision)"
echo "armcl revision: $REV"

BUILD="$HERE/build"
rm -rf "$BUILD"
mkdir -p "$BUILD"
cd "$BUILD"

CFLAGS=(--abi=eabi --code_state=32 --endian=big --silicon_version=4
	-O2 --symdebug:none --c99 --diag_warning=225 --display_error_number
	--emit_warnings_as_errors -I"$HERE" -I"$ARMCL_ROOT/include")

for src in start.asm stub_main.c f05_logic.c; do
	"$CL" "${CFLAGS[@]}" -c "$HERE/$src" --output_file="${src%.*}.obj"
done
[ -f "$HERE/f05_hw.c" ] && "$CL" "${CFLAGS[@]}" -c "$HERE/f05_hw.c" --output_file=f05_hw.obj

"$CL" "${CFLAGS[@]}" -z --diag_suppress=10063 "$HERE/stub.cmd" -o stub.out -m stub.map \
	--warn_sections --reread_libs *.obj

# 0x120 bytes of stack (F05_STACK_BYTES); keep a quarter in reserve for
# the start.asm frame and anything the listing cannot show.
"$ARMCL_ROOT/bin/armdis" stub.out | python3 "$ROOT/tools/stack_depth.py" 216

python3 "$ROOT/tools/gen_stub_inc.py" --compiler "armcl $REV" \
	--abi-header "$HERE/f05_abi.h" stub.out "$ROOT/src/tms470r1f05_stub.inc"
