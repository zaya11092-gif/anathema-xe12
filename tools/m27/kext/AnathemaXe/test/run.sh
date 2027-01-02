#!/bin/bash
# run.sh: AnathemaXe's own source, core and user client, as a program on a made-up IOKit and a simulated chip (driver_test.cpp).
# SRC=FOLDER: another version of the driver. KEEP=FOLDER: the program stays there. Touches no hardware.
set -euo pipefail
cd "$(dirname "$0")"; S=${SRC:-$(cd .. && pwd)}
if [ -n "${KEEP:-}" ]; then O=$KEEP; mkdir -p "$O"; else O=$(mktemp -d); trap 'rm -rf -- "$O"' EXIT; fi
# the register access and the program's memory are the test's; the processor's own instructions go, Apple's headers are empty
cat "$S/AnathemaXe.cpp" | sed -e "/#include \"AnathemaXeClient.inc\"/{r $S/AnathemaXeClient.inc
d}" | sed -E '/^static inline (uint32_t R|void W)\(/d; s/__asm__ volatile\([^;]*\);/;/; s|^#include "\.\./shared/user_memory.h".*||' > "$O/driver.inc"
sed -nE 's/^#include <([^>]*\/[^>]*)>.*/\1/p' "$O/driver.inc" | while read -r h; do mkdir -p "$O/$(dirname "$h")"; : > "$O/$h"; done
${CXX:-clang++} -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=vptr,function,alignment \
    -I"$O" -I"$S" -I.. -o "$O/t" driver_test.cpp
[ -n "${SRC:-}" ] || { bash chips_test.sh; bash off_test.sh; }
ASAN_OPTIONS=detect_leaks=0:hard_rss_limit_mb=3000 "$O/t" "$@"
