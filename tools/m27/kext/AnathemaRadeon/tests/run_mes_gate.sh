#!/bin/bash
# The GC 11.5 chips' MES slot check, cut out of the stage gate, on a discovered block list of each kind.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
sed -n '/^enum { MES_SLOT/p; /^enum { B_COMMON/,/};/p' xkpi_amdgpu.c > "$tmp/mes_bits.inc"
sed -n '/^\tif (xkpi_chip->gc == XKPI_GC115 && (active->ip_block_mask & B_MES)) {$/,/^\t}$/p' xkpi_amdgpu.c > "$tmp/mes_gate.inc"
${CC:-clang} -Wall -Werror -Wno-unused -fsanitize=address,undefined -fno-sanitize-recover=all -g -I"$tmp" -o "$tmp/t" tests/mes_gate_test.c
"$tmp/t"
