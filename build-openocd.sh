#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build OpenOCD with the tms470r1f05 F05 flash driver.
#
# Clones upstream at a pinned commit, copies this repository's driver
# sources in, applies a registration-only patch, and installs to $PREFIX.
# Upstream's own src/flash/nor/tms470.c is never modified.
#
# By default it also applies patches/0002 (live DCC access to a running
# ARM7/ARM9 core: `arm7_9 dcc_status`, `dcc_write`, `dcc_read`). It only
# adds commands. DCC=0 builds without it.
#
#   SRC=...          upstream checkout   (default ./build/openocd)
#   PREFIX=...       install prefix      (default ./build/install)
#   UPSTREAM_URL=... clone source        (default openocd-org on GitHub)
#   UPSTREAM_PIN=... commit              (bump deliberately, never implicitly)
#   DCC=0            skip the live-DCC patch (default 1)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="${SRC:-$HERE/build/openocd}"
PREFIX="${PREFIX:-$HERE/build/install}"
UPSTREAM_URL="${UPSTREAM_URL:-https://github.com/openocd-org/openocd.git}"
UPSTREAM_PIN="${UPSTREAM_PIN:-2741efc60ae03e2a5fea707685df59a3c4256437}"
DCC="${DCC:-1}"

if [ ! -d "$SRC/.git" ]; then
	echo "== cloning upstream OpenOCD from $UPSTREAM_URL"
	mkdir -p "$(dirname "$SRC")"
	git clone "$UPSTREAM_URL" "$SRC"
fi

cd "$SRC"
echo "== pinning upstream to $UPSTREAM_PIN"
git fetch --all --tags --quiet || true
git checkout -f -q "$UPSTREAM_PIN"
git clean -fdq src/flash/nor
git checkout -- src/flash/nor src/target

echo "== copying driver sources"
for f in tms470r1f05.c tms470r1f05_layout.c tms470r1f05_layout.h \
	 tms470r1f05_keys.c tms470r1f05_keys.h tms470r1f05_psa.c \
	 tms470r1f05_psa.h tms470r1f05_stub.inc; do
	cp "$HERE/src/$f" src/flash/nor/
done
cp "$HERE/stub/f05_abi.h" src/flash/nor/

echo "== applying registration patch"
git apply "$HERE/patches/0001-register-tms470r1f05.patch"
if [ "$DCC" != 0 ]; then
	echo "== applying live-DCC patch"
	git apply "$HERE/patches/0002-arm7_9-live-dcc-commands.patch"
fi

echo "== bootstrap + configure"
./bootstrap >/dev/null
./configure --prefix="$PREFIX" --enable-ftdi --enable-dummy >/dev/null

echo "== build"
make -j"$(nproc)" >/dev/null
make install >/dev/null

echo
echo "Built: $PREFIX/bin/openocd"
"$PREFIX/bin/openocd" --version 2>&1 | head -1
