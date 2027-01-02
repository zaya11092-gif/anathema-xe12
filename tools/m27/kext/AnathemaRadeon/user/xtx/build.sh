#!/bin/bash
# SPDX-License-Identifier: MIT
# Build the optional comparison client, never run it.
set -euo pipefail
[[ $# == 1 ]] || { echo "usage: $0 OUTPUT_DIRECTORY" >&2; exit 64; }
mkdir -p "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")"
if [[ -z ${LIBDRM_INC:-} ]]; then
    LIBDRM_INC="$(pkg-config --variable=includedir libdrm)/libdrm"
fi
flags=(-O2 -Wall -Wextra -Werror)
"${CXX:-c++}" -std=c++17 -fno-exceptions -fno-rtti "${flags[@]}" -c packet.cpp -o "$out/packet.o"
case "$(uname -s)" in
    Darwin) backend=(native.c ../andrm.c) ;;
    Linux) backend=() ;;
    *) echo "Supported platforms: Darwin or Linux" >&2; exit 1 ;;
esac
"${CC:-cc}" -std=gnu11 "${flags[@]}" -I"$LIBDRM_INC" xtx.c "${backend[@]}" "$out/packet.o" -o "$out/xtx"
