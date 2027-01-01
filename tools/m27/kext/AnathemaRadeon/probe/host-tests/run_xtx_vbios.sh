#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail

cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

cc="${CC:-clang}"
cxx="${CXX:-clang++}"
flags=(
    -Wall -Wextra -Werror -pedantic -UNDEBUG
    -fsanitize=address,undefined -fno-sanitize-recover=all
)

echo "+ $cc -std=c11 ${flags[*]} xtx_vbios_test.c -o $tmp/test_c11"
"$cc" -std=c11 "${flags[@]}" xtx_vbios_test.c -o "$tmp/test_c11"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test_c11"

echo "+ $cxx -x c++ -std=c++17 ${flags[*]} xtx_vbios_test.c -o $tmp/test_cxx17"
"$cxx" -x c++ -std=c++17 "${flags[@]}" xtx_vbios_test.c -o "$tmp/test_cxx17"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test_cxx17"
