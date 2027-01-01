#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
# A misspelled selector must not pass after checking only the built-in fixtures.
if (( $# > 1 )) || [[ $# == 1 && $1 != --610m-stdin && $1 != --xtx-stdin ]]; then
    echo "usage: $0 [--610m-stdin | --xtx-stdin]" >&2
    exit 2
fi
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
mkdir "$tmp/IOKit" "$tmp/sys" "$tmp/linux"
echo '#include <stdint.h>' > "$tmp/linux/types.h"
trap 'rm -f "$tmp/boot_console.inc" "$tmp/fbguard.o" "$tmp/apu" "$tmp/linux/types.h" "$tmp/present_source.inc" "$tmp/read_pipes.inc" "$tmp/replay" "$tmp/test" "$tmp/probe.o" "$tmp/IOKit/IOReturn.h" "$tmp/sys/param.h" "$tmp/sys/systm.h"; rmdir "$tmp/linux" "$tmp/IOKit" "$tmp/sys" "$tmp"' EXIT
echo 'typedef int IOReturn;' > "$tmp/IOKit/IOReturn.h"
flags=(-Wall -Wextra -Werror -I"$tmp")
"${CC:-cc}" -std=gnu11 "${flags[@]}" -c probe/radeon_probe.c -o "$tmp/probe.o"
for test in sdma scanout mapped dual_radeon radeon_copy present_pages; do
    "${CXX:-c++}" -std=gnu++17 -fno-rtti -fno-exceptions "${flags[@]}" "tests/${test}_test.cpp" "$tmp/probe.o" -o "$tmp/test"
    "$tmp/test"
    if [[ $test == radeon_copy ]]; then
        "${CXX:-c++}" -std=gnu++17 "${flags[@]}" tests/xtx_replay.cpp "$tmp/probe.o" -o "$tmp/replay"
        expect_refusal() {
            local want=$1 result rc=0
            shift
            result=$("$tmp/replay" "$@" 2>&1) || rc=$?
            if [[ $rc != 1 || $result != "$want" ]]; then
                echo "unexpected replay result ($rc): $result" >&2
                exit 1
            fi
        }
        echo "Synthetic XTX and 610M discovery fixtures"
        "$tmp/test" --emit-xtx | "$tmp/replay"
        "$tmp/test" --emit-apu > "$tmp/apu"
        expect_refusal "XTX rejected IP table v3 (1 die, 2 records, GC 10.3.0, SDMA 5.2.0)" < "$tmp/apu"
        "$tmp/replay" --610m < "$tmp/apu"
        "$tmp/test" --emit-xtx | expect_refusal "610M rejected IP table v3 (1 die, 2 records, GC 11.0.0, SDMA 6.0.0)" --610m
        printf 'not a discovery table' | expect_refusal "610M: no usable IP records" --610m
        check_primary() {
            local emit=$1 profile=$2 gc=$3 sdma=$4 issue detail records
            shift 4
            local block g s prefix
            for block in GC SDMA; do
                "$tmp/test" "$emit" "$block" clean | "$tmp/replay" "$@" |
                    grep -Fx "IP table v3, 4 records, GC $gc, SDMA $sdma" > /dev/null
            done
            for issue in marked missing duplicate secondary other-die; do
                records=4
                g=$gc s=$sdma
                case $issue in
                    marked)    detail="harvest-marked primary" ;;
                    missing)   detail="primary missing base entries" ;;
                    duplicate) detail="duplicate primary rows"; records=5 ;;
                    secondary) detail="no primary row"; g=unknown; s=unknown ;;
                    other-die) detail="no primary row"; g=unknown; s=unknown; records=3 ;;
                esac
                prefix="$profile rejected IP table v3 (2 dies, $records records"
                "$tmp/test" "$emit" GC "$issue" | expect_refusal "$prefix, GC $g [$detail], SDMA $sdma)" "$@"
                "$tmp/test" "$emit" SDMA "$issue" | expect_refusal "$prefix, GC $gc, SDMA $s [$detail])" "$@"
            done
        }
        check_primary --emit-xtx XTX 11.0.0 6.0.0
        check_primary --emit-apu 610M 10.3.0 5.2.0 --610m
        if (( $# )); then
            case $1 in
                --610m-stdin) echo "Supplied 610M discovery record"; "$tmp/replay" --610m ;;
                --xtx-stdin)  echo "Supplied XTX discovery record"; "$tmp/replay" ;;
            esac
            echo "Supplied record passed CPU replay"
        fi
    fi
done
# Only standard C types, formatting and page rounding are needed by the planner.
cat > "$tmp/sys/param.h" <<'STUB'
// SPDX-License-Identifier: MIT
#include <stdint.h>
#define PAGE_SIZE 4096ULL
#define roundup2(v, a) (((v) + (a) - 1) & ~((a) - 1))
STUB
printf '%s\n' '// SPDX-License-Identifier: MIT' '#include <stdio.h>' '#include <string.h>' > "$tmp/sys/systm.h"
"${CC:-cc}" -std=gnu11 "${flags[@]}" -c lkpi/fbguard.c -o "$tmp/fbguard.o"
"${CC:-cc}" -std=gnu11 "${flags[@]}" tests/desktop_guard.c "$tmp/fbguard.o" -o "$tmp/test"
"$tmp/test"
sed -n '/^xb_boot_console(/,/^}/p; /^xb_boot_fb(/,/^}/p' xb/xb_xnu.cpp | sed 's/^xb_boot_/int xb_boot_/' > "$tmp/boot_console.inc"
"${CXX:-c++}" -std=gnu++17 "${flags[@]}" tests/boot_console.cpp "$tmp/fbguard.o" -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" -std=gnu11 "${flags[@]}" tests/guard_read.c -o "$tmp/test"
"$tmp/test"
"${CXX:-c++}" -std=gnu++17 -fno-rtti -fno-exceptions "${flags[@]}" tests/boot_surface_test.cpp "$tmp/probe.o" -o "$tmp/test"
"$tmp/test"

# Compile the real callers with host stand-ins. A renamed or missing function
# must break the build rather than silently falling back to a test copy.
sed -n '/^static struct present_source {/,/^} sources\[/p; /^present_source_for(/,/^}/p' AnathemaRadeon.cpp | sed 's/^present_source_for(/static int present_source_for(/' > "$tmp/present_source.inc"
sed -n '/^read_pipe_reg(/,/^}/p; /^read_pipes(/,/^}/p' xkpi_guard.c | sed 's/^read_/static int read_/' > "$tmp/read_pipes.inc"
"${CXX:-c++}" -std=gnu++17 "${flags[@]}" tests/present_source_test.cpp -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" -std=gnu11 "${flags[@]}" tests/read_pipes.c lkpi/fbguard.c -o "$tmp/test"
"$tmp/test"

"${CXX:-c++}" -std=gnu++17 "${flags[@]}" tests/apu_primary.cpp "$tmp/fbguard.o" -o "$tmp/test"
"$tmp/test"

# Run the XTX transport and identity checks with both P0 build configurations.
bash tests/run_xtx_aperture.sh
bash tests/run_xtx_identity.sh
bash tests/run_xtx_guard.sh
