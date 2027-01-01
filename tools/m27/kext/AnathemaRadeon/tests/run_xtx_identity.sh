#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")"
probe=${1:-../probe}
tmp=$(mktemp -d)
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
for mode in -URADEON_P0_APERTURE_ONLY -DRADEON_P0_APERTURE_ONLY=1; do
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror "$mode" -I"$probe" xtx_identity_test.c "$probe/radeon_probe.c" -o "$tmp/check"
    "$tmp/check"
done
