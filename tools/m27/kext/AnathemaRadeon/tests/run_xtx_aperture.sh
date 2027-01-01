#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/xtx_aper.inc" "$tmp/p.o" "$tmp/check"; rmdir "$tmp"' EXIT
sed -n '/^int aper(/,/^}/p; /^UInt8 discoveryBars(/,/^}/p; /^const char \*reportDiscovery(/,/^}/p' probe/AnathemaRadeonP0.cpp > "$tmp/xtx_aper.inc"
for mode in -URADEON_P0_APERTURE_ONLY -DRADEON_P0_APERTURE_ONLY=1; do
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror "$mode" -c probe/radeon_probe.c -o "$tmp/p.o"
    "${CXX:-c++}" -std=gnu++17 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -I"$tmp" tests/xtx_aperture.cpp "$tmp/p.o" -o "$tmp/check"
    "$tmp/check"
done
