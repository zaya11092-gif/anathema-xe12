#!/bin/bash
# test_driver.sh: AnathemaCPPC.cpp itself as a program on ../shared/test_iokit.h: start, sleeps, unload, odd registers.
# SRC=FILE: another version of it. Touches no register of this PC.
set -euo pipefail
cd "$(dirname "$0")"
O=$(mktemp -d); trap 'rm -rf -- "$O"' EXIT
mkdir -p "$O/IOKit" "$O/pexpert"; : > "$O/IOKit/IOLib.h"; : > "$O/IOKit/IOService.h"; : > "$O/pexpert/pexpert.h"
sed 's/^    __asm__.*cpuid.*/    madeUpCpuid(leaf, r);/; s/^    __asm__.*wrmsr.*/    madeUpWrite(msr, v);/' "${SRC:-AnathemaCPPC.cpp}" > "$O/driver.inc"
${CXX:-clang++} -std=gnu++17 -w -I"$O" -I. -o "$O/t" test_driver.cpp
"$O/t"
