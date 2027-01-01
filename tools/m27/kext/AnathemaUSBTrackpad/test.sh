#!/bin/bash
# test.sh: AnathemaUSBTrackpad.cpp itself as a program, on a made-up USB: first with a made-up format (test/pad_format_fake.h), then
# with the pad's own; then the format alone.
# RECORDING=FILE: only a recording of a real pad through the driver (test_driver.cpp). SAN=thread: races instead of memory faults. SRC=FILE: another copy of the driver, only it is tested (test/mutants.py)
set -euo pipefail
cd "$(dirname "$0")"
O=$(mktemp -d); trap 'rm -rf -- "$O"' EXIT
mkdir -p "$O/IOKit/hid" "$O/IOKit/usb" "$O/IOKit/pwr_mgt" "$O/kern" "$O/pexpert"
D=${SRC:-AnathemaUSBTrackpad.cpp}; SAN=${SAN:-address,undefined}
for h in $(sed -n 's/^#include <\(.*\)>/\1/p' "$D"); do : > "$O/$h"; done
[ "$SAN" != thread ] || SAN="thread -DRACES -Wno-atomic-implicit-seq-cst"
driver() {      # pad_format.h, further switches
    sed -e "s|#include \"pad_format.h\"|#include \"$1\"|" -e "s|#include \"\([^/].*\)\"|#include \"$PWD/\1\"|" "$D" > "$O/driver.inc"
    shift
    nice -n 39 clang++ -std=gnu++17 -g -O1 -Wall -Wno-unused-parameter -Wno-inconsistent-missing-override -Wno-unused-private-field \
        -Wno-unused-function -Wno-bitwise-op-parentheses -fsanitize=$SAN -fno-sanitize-recover=all -fno-access-control "$@" -I"$O" -o "$O/t" test/test_driver.cpp -pthread
    timeout 300 "$O/t"
}
[ -n "${RECORDING:-}" ] || driver test/pad_format_fake.h
driver pad_format.h -DREAL_FORMAT
[ -z "${SRC:-}${RECORDING:-}" ] || exit 0
nice -n 39 clang++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all test/pad_format_test.cpp -o "$O/f"
"$O/f" "${REPORTS:-200000}"
