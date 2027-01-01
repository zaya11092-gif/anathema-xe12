#!/bin/bash
# SPDX-License-Identifier: MIT
# XTX host file-provider model. Synthetic files only.
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test"; rmdir "$tmp"' EXIT
flags=(-std=gnu11 -Wall -Wextra -Werror -UNDEBUG -g -O1 -pthread)
memory=(-fsanitize=address,undefined -fno-sanitize-recover=all)
"${CC:-cc}" "${flags[@]}" "${memory[@]}" xtx_c8_set_test.c -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" "${flags[@]}" "${memory[@]}" xtx_fw_files_test.c ../../shared/fw_check.c -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" "${flags[@]}" -fsanitize=thread xtx_fw_files_test.c ../../shared/fw_check.c -o "$tmp/test"
"$tmp/test"
