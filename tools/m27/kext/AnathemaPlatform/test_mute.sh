#!/bin/bash
# the host test of mute_latch.h, then with each of its rules broken: every one has to be noticed
set -euo pipefail; cd "$(dirname "$0")"; T=$(mktemp -d); trap 'rm -rf -- "$T"' EXIT; CXX=${CXX:-g++}
$CXX -std=gnu++17 -Wall -Werror -fsanitize=address,undefined -o "$T/t" test_mute.cpp; "$T/t"
cp ec_query.h test_mute.cpp "$T/"; n=0
while IFS= read -r line; do
    FROM="${line%% =>*}" TO="${line#*=>}" python3 -I -c 'import os,sys; s=open("mute_latch.h").read(); f,t=os.environ["FROM"],os.environ["TO"]; assert s.count(f)==1,(s.count(f),f); open(sys.argv[1],"w").write(s.replace(f,t))' "$T/mute_latch.h"
    $CXX -std=gnu++17 -w -o "$T/w" "$T/test_mute.cpp"
    if timeout 60 "$T/w" >/dev/null 2>&1; then echo "NOT NOTICED: $line"; exit 1; fi; n=$((n+1))
done <<'M'
 || a == 0xff =>
a != b ||  =>
if (now != MUTE_ON) return now; =>
*value & (uint8_t)~MUTE_BIT => 0
MUTE_AT = 0x30 => MUTE_AT = 0x31
!ec_access(p, MUTE_AT, &b, 0) => (b = a, false)
now == MUTE_ON ? MUTE_REFUSED : now => MUTE_LIFTED
if (refused >= MUTE_TRIES) return false; =>
if (r == MUTE_REFUSED) refused++; =>
if (r == MUTE_OFF || r == MUTE_LIFTED) refused = 0; =>
void woke() { refused = 0; } => void woke() { }
return used < MUTE_BURST; => return true;
back >= used ? 0 : used - (uint32_t)back => used
M
echo "$n rules broken, all noticed"
