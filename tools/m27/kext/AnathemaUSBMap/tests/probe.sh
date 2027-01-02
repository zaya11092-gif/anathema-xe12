#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
headers=("$tmp"/IOKit/{IOService,IOLib,IORegistryEntry,IODeviceTreeSupport,pci/IOPCIDevice}.h)
trap 'rm -f "$tmp/probe" "${headers[@]}" && rmdir "$tmp/IOKit/pci" "$tmp/IOKit" "$tmp"' EXIT
mkdir -p "$tmp/IOKit/pci"
touch "${headers[@]}"
flags=(-std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter)
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-sanitize-recover=all); fi
"${CXX:-c++}" "${flags[@]}" -I"$tmp" probe.cpp -o "$tmp/probe"
"$tmp/probe"
echo 'USB map probe fixture passed'
