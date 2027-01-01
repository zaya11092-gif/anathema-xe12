#!/bin/bash
# SPDX-License-Identifier: MIT
# The standalone display guard: host tests with synthetic registers. With ASIC_REG set to AMD's MIT asic_reg
# include folder, the register constants are compared with it as well. No hardware access.
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
flags=(-Wall -Wextra -Werror -pedantic)
"${CC:-cc}" -std=c11 "${flags[@]}" xtx_guard_test.c -o "$tmp/check"
"$tmp/check"
"${CXX:-c++}" -std=c++17 "${flags[@]}" -x c++ xtx_guard_test.c -o "$tmp/check"
"$tmp/check"
if [[ -n "${ASIC_REG:-}" ]]; then
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -I"$ASIC_REG" xtx_guard_regs.c -o "$tmp/check"
    "$tmp/check"
    echo "Navi 31 display guard matches the AMD headers"
fi
