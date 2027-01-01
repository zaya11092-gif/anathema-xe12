#!/bin/bash
# fw_file_test.sh FOLDER [mutants]: fw_file.cpp (SRC=FILE another one) unloaded while it waits, with real threads
set -e; cd "$(dirname "$0")"; t=$1; mkdir -p "$t"; src=${SRC:-../fw_file.cpp}
grep -v '^#include' "$src" > "$t/fw_file.inc"
${CXX:-clang++} -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -I"$t" fw_file_test.cpp -lpthread -o "$t/fw_file_test"
[ -z "${BUILD_ONLY:-}" ] || exit 0
timeout 60 "$t/fw_file_test"
[ "$2" = mutants ] || exit 0
. ../../AnathemaWiFi/test/judge.sh
i=0 missed=0
while IFS='|' read -r what edit; do i=$((i + 1)); mkdir -p "$t/m$i"; perl -0pe "$edit" "$src" > "$t/m$i/m.cpp"
	cmp -s "$src" "$t/m$i/m.cpp" && { echo "VOID $i: $what changes nothing"; missed=$((missed + 1)); continue; }
	if ! SRC=$t/m$i/m.cpp BUILD_ONLY=1 bash fw_file_test.sh "$t/m$i" > "$t/m$i/log" 2>&1; then echo "does not build $i: $what"; missed=$((missed + 1)); continue; fi
	if judge "$i: $what" "$t/m$i/log" 60 "$t/m$i/fw_file_test"; then echo "caught $i: $what: $SEEN"; else missed=$((missed + 1)); fi
done <<'M'
does not wait for the thread|s/while \(gWaiters\)/while (0)/
does not wake the thread|s/\t\tIOLockWakeup\(gLock, &gStop, false\);\n//
thread does not look|s/&& !stopped\(\);\) \{/;) {/
file not freed|s/IOFreeAligned\(const_cast[^\n]*\n/;\n/
file freed, still offered|s/(IOFreeAligned\(const_cast[^\n]*\n)\t\t\tgData\[i\] = nullptr;/$1/
property stays|s/w\.nub->removeProperty\([^\n]*kMissing\);/;/
tries stay counted|s/(\t\t)(w\.nub->removeProperty\(w\.ms)/$1if (!w.ms) $2/
not matched again after the pause|s/(w\.first\(\);\n\t\t\t)w\.nub->registerService\(\);/$1;/
matched again though unloaded|s/isInactive\(\) && !stopped\(\)\) \{\n/isInactive()) {\n/
matched again though the card went|s/if \(!w\.nub->isInactive\(\) && !stopped\(\)\) \{\n/if (!stopped()) {\n/
first step left out|s/\t\t\t\tw\.first\(\);/\t\t\t\t;/
first step after the match|s/(\t\t\tif \(w\.first\)\n\t\t\t\tw\.first\(\);\n)(\t\t\tw\.nub->registerService\(\);\n)/$2$1/
idle without looking|s/bool idle = !gWaiters;/bool idle = true;/
idle waits for ever|s/while \(gWaiters && IOLockSleepDeadline\(gLock, &gWaiters, until, THREAD_UNINT\) != THREAD_TIMED_OUT\)/while (gWaiters \&\& (IOLockSleep(gLock, \&gWaiters, THREAD_UNINT), 1))/
stop stays on after a refusal|s/(bool idle = !gWaiters;\n)\tgStop = false;\n/$1/
no pause|s/\t\tnap\(w\.nub, w\.ms\);\n//
card not given back|s/\tw\.nub->release\(\);\n//
stop stays on|s/\t\tgStop = false;\n//
thread does not see its card go|s/ && !nub->isInactive\(\) && IOLock/ \&\& IOLock/
card's thread not waited for|s/held \|= h == nub;/;/
waits for all cards' threads|s/held \|= h == nub;/held |= h != nullptr;/
only the first 64 places looked at|s/return w\[i \/ 64\] >>/return i < 64 \&\& w[0] >>/
places over 64 noted as low ones|s/void add\(int i\) \{ w\[i \/ 64\]/void add(int i) { w[0]/
goes on and on in its pause|s/while \(!gStop && !nub->isInactive\(\) && IOLockSleepDeadline\([^\n]*\n\t\t;/while (true) { IOLockUnlock(gLock); IOLockLock(gLock); }/
lock not freed|s/\t\tIOLockFree\(gLock\);\n//
M
echo "fw_file mutants: $i tried, $missed missed"; [ $missed = 0 ]
