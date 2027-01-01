#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test"; rmdir "$tmp"' EXIT
flags=(-Wall -Wextra -Werror -pedantic -UNDEBUG)
"${CC:-cc}" -std=c11 "${flags[@]}" xtx_fw_intake.c -o "$tmp/test"
"$tmp/test"
"${CXX:-c++}" -x c++ -std=c++17 "${flags[@]}" xtx_fw_intake.c -o "$tmp/test"
"$tmp/test"
