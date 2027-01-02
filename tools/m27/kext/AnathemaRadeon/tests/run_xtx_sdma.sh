#!/bin/bash
# SPDX-License-Identifier: MIT
# Host-only. No device transports are linked or invoked.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
cleanup() {
    for file in "$tmp"/*; do
        if [[ -f $file ]]; then unlink "$file"; fi
    done
    if [[ -d "$tmp/IOKit" ]]; then
        rm -f "$tmp/IOKit/IOReturn.h"
        rmdir "$tmp/IOKit"
    fi
    rmdir "$tmp"
}
trap cleanup EXIT
if [[ -z ${LIBDRM_INC:-} ]]; then
    LIBDRM_INC="$(pkg-config --variable=includedir libdrm)/libdrm"
fi
cc=${CC:-cc}
cxx=${CXX:-c++}
flags=(-O1 -g -Wall -Wextra -Werror -UNDEBUG -I. -Iuser/xtx -I"$tmp" -I"$LIBDRM_INC")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -fno-sanitize-recover=all)
fi

"$cxx" -std=c++17 "${flags[@]}" tests/xtx/sdma_boundaries.cpp -o "$tmp/packets"
"$tmp/packets"
"$cxx" -std=c++17 -fno-rtti -fno-exceptions "${flags[@]}" -c user/xtx/packet.cpp -o "$tmp/packet.o"
"$cc" -std=gnu11 "${flags[@]}" tests/xtx/verify_test.c -o "$tmp/verify"
"$tmp/verify"
"$cc" -std=gnu11 "${flags[@]}" tests/xtx/test.c "$tmp/packet.o" -o "$tmp/test"
"$tmp/test"

# Compile the same driver and client code with host stand-ins for IOKit,
# kernel allocation and copying. Neither client entry point is built.
sed -n '/^#define LINUX_IOCTL_MIN_PTR /p; /^struct submission {/,/^}$/p' xkpi_gate.c > "$tmp/submission.inc"
"$cc" -std=gnu11 "${flags[@]}" tests/xtx/submission_copy.c -o "$tmp/submission"
"$tmp/submission"
sed '/^int main(void)/,$d' tests/xtx/test.c > "$tmp/transport.inc"
sed -n '/^static int xtx_open_node(void)/,/^}$/p' user/xtx/xtx.c > "$tmp/client_open.inc"
sed -n '/^static int issue(/,/^}$/p; /^static void \*map_bo(/,/^}$/p; /^static int unmap_bo(/,/^}$/p' user/xtx/xtx.c > "$tmp/client_maps.inc"
sed -n '/^static void report_ip(/,/^}$/p; /^static const char \*xtx_run(/,/^}$/p; /^static int xtx_result(/,/^}$/p' user/xtx/xtx.c > "$tmp/client_result.inc"
sed -n '/^typedef uint32_t port;/,/^int64_t andrm_be_user_now(/{ /^int64_t /!p; }' user/xtx/native.c > "$tmp/native.inc"
"$cc" -std=gnu11 "${flags[@]}" -pthread tests/xtx/xtx_client.c user/andrm.c "$tmp/packet.o" -o "$tmp/client"
if ! "$tmp/client" 2>"$tmp/diagnostics"; then
    cat "$tmp/diagnostics" >&2
    exit 1
fi
[[ $(grep -Fxc 'Mock XTX: readback, source, guard or packet mismatch' "$tmp/diagnostics") == 1 ]]
[[ $(grep -Fxc 'Mock XTX: fence wait failed or timed out' "$tmp/diagnostics") == 1 ]]
[[ $(grep -c '^render connection close:' "$tmp/diagnostics") == 2 ]]
grep -Fxq 'No AnathemaRadeon service. No GPU submission.' "$tmp/diagnostics"
grep -Fxq 'Ambiguous Radeon services.' "$tmp/diagnostics"
# The first identity refusal is a failed ABI check. No PCI fields are valid yet.
first=$(grep -Em1 '^(AnathemaRadeon PCI |Unexpected PCI identity)' "$tmp/diagnostics")
[[ $first == 'Unexpected PCI identity or gate ABI.' ]]
[[ $(grep -Fxc 'Unexpected PCI identity or gate ABI.' "$tmp/diagnostics") == 8 ]]
[[ $(grep -Fxc 'AnathemaRadeon PCI 75:00.0 1002:13c0 rev 81 subsystem 1234:abcd' "$tmp/diagnostics") == 1 ]]
[[ $(grep -Fxc 'AnathemaRadeon PCI 2a:1b.0 1002:744c rev c8 subsystem 1eae:7901' "$tmp/diagnostics") == 1 ]]
grep -Fxq 'AnathemaRadeon PCI 03:00.0 1002:744c rev c8 subsystem 1eae:7901' "$tmp/diagnostics"

# 26 cases, minus two wrong devices and three failed queries. Zero data is a successful reply.
[[ $(grep -c '^Mock XTX GC ' "$tmp/diagnostics") == 21 ]]
grep -Fxq 'Mock XTX GC 0.0 discovery 0x000000, SDMA 0.0 discovery 0x000000, SDMA ring mask 0x00000000, SDMA IB start/size alignment 0/0 bytes' "$tmp/diagnostics"
report='Mock XTX GC 11.0 discovery 0x0b0000, SDMA 6.0 discovery 0x060000, SDMA ring mask'
grep -Fxq "$report 0x00000000, SDMA IB start/size alignment 256/4 bytes" "$tmp/diagnostics"
for size in 4 32 64; do
    grep -Fxq "$report 0x00000001, SDMA IB start/size alignment 256/$size bytes" "$tmp/diagnostics"
done
grep -Fq 'Mock XTX GC 11.0 discovery 0x0a0300, SDMA 6.0 discovery 0x060000,' "$tmp/diagnostics"

# Compare the actual client IB to both discovery-based plans at identical VAs.
mkdir "$tmp/IOKit"
echo 'typedef int IOReturn;' > "$tmp/IOKit/IOReturn.h"
"$cc" -std=gnu11 "${flags[@]}" -c probe/radeon_probe.c -o "$tmp/probe.o"
"$cxx" -std=gnu++17 "${flags[@]}" tests/radeon_copy_test.cpp "$tmp/probe.o" -o "$tmp/emit"
"$tmp/emit" --emit-apu > "$tmp/apu"
"$tmp/emit" --emit-xtx > "$tmp/xtx"
"$cc" -std=gnu11 "${flags[@]}" -c tests/xtx/dual_transport.c -o "$tmp/dual.o"
"$cxx" -std=gnu++17 "${flags[@]}" tests/xtx/dual_replay.cpp "$tmp/dual.o" "$tmp/packet.o" "$tmp/probe.o" -o "$tmp/dual"
"$tmp/dual" "$tmp/apu" "$tmp/xtx"
