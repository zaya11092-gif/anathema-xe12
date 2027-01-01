#!/bin/bash
# SPDX-License-Identifier: MIT
# Host tests. Exercise service prerequisites, presentation cache cleanup and fences.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
flags=(-O1 -g -Wall -Wextra -Werror -UNDEBUG -I. -I"$tmp")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-sanitize-recover=all); fi

python3 -IB - <<'PY'
import plistlib
from pathlib import Path

def personalities(path):
    return list(plistlib.loads(Path(path).read_bytes())['IOKitPersonalities'].values())

main, = personalities('Info.plist')
assert main['IOClass'] == 'AnathemaRadeon'
assert main['IOProviderClass'] == 'IOPCIDevice'
devices = {int(value, 16) for value in main["IOPCIMatch"].split()}
assert 0x16381002 in devices
assert devices.isdisjoint({0x744c1002, 0x13c01002})
p0, = personalities('probe/Info.plist')
assert p0['IOClass'] == 'AnathemaRadeonP0'
print('No automatic 744c or 13c0 match, P0 has its own service class')
PY

# As in run_scanout.sh, compile the actual functions against small host stand-ins.
sed -n '/^AnathemaRadeon::probe(/,/^}$/p' AnathemaRadeon.cpp > "$tmp/probe.inc"
sed -n '/^static const struct xkpi_chip chips\[\] = {/,/^};/p' xkpi_amdgpu.c > "$tmp/chips.inc"
sed -n '/^xkpi_gate_enable(/,/^}$/p' xkpi_gate.c > "$tmp/enable.inc"
sed -n '/^xkpi_vm_setup(/,/^}$/p' xkpi_bomem.c > "$tmp/vm.inc"
mkdir -p "$tmp/stubs/linux"
echo '#include <stdint.h>' > "$tmp/stubs/linux/types.h"
"${CXX:-c++}" -std=gnu++17 "${flags[@]}" -I"$tmp/stubs" tests/xtx_service.cpp -o "$tmp/service"
"$tmp/service" | sed '/^AnathemaRadeon: gate /d'

sed -n -e '/^static struct present_source {/,/^static bool presentDead;/p' \
    -e '/^present_source_for(/,/^}/p' AnathemaRadeon.cpp |
    sed 's/^present_source_for(/static int present_source_for(/' > "$tmp/present_source.inc"
sed -n '/^AnathemaRadeon::callPlatformFunction(/,/^}/p' AnathemaRadeon.cpp > "$tmp/present_call.inc"
"${CXX:-c++}" -std=c++17 "${flags[@]}" tests/xtx_present_cleanup.cpp -o "$tmp/cleanup"
"$tmp/cleanup"
for path in success timeout error; do "$tmp/cleanup" "$path"; done

sed -n -e '/^struct source {/,/^#define NODE(/p' \
    -e '/^static struct amdgpu_device \*present_dev;/,/^static uint32_t panel_row/p' \
    -e '/^xkpi_present_copy(/,/^}$/p' xkpi_present.c |
    sed 's/^xkpi_present_copy(/int xkpi_present_copy(/' > "$tmp/present_copy.inc"
"${CC:-cc}" -std=gnu11 "${flags[@]}" tests/xtx_present_copy.c -o "$tmp/copy"
"$tmp/copy" | sed '/^AnathemaRadeon: present: copy failed /d'
