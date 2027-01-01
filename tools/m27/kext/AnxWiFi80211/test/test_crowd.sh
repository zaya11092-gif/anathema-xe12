#!/bin/bash
# More networks around than the list has places: macOS asks for the joined one right after the link is up (request 433) and leaves at once
# (reason 10) when there is no answer. The list and the answer are the controller's own code. SPDX-License-Identifier: BSD-3-Clause
# test_crowd.sh FOLDER [mutants]; SRC, HDR=FILE another AnxWiFiController.cpp, .h
set -e; cd "$(dirname "$0")"; t=$1; mkdir -p "$t"; S=${SRC:-../src/AnxWiFiController.cpp} H=${HDR:-../include/AnxWiFiController.h}
body() { awk -v f="$1(" 'index($0, f) && !/^\t/ {on=1} on {print} on && /^}/ {n++; exit} END {exit !n}' "$S"; }
{ body AnxWiFiController::findBss; ! grep -q ::keepJoined "$S" || { echo '#define KEEPS 1'; body AnxWiFiController::placeForBss; body AnxWiFiController::keepJoined; }; body fillBeaconMeta; body AnxWiFiController::onScanResult; body AnxWiFiController::reqBssInfo; } > "$t/crowd.inc"
awk '/^\tstruct Bss \{/ {on=1} on && /kMaxBss =|bssSeen|bssLost|^\t\t|^\tstruct|^\t};/ {print} /kMaxBss =/ {n++} /Bss \*bss/ {exit} END {exit !n}' "$H" > "$t/crowd_list.inc"
${CXX:-clang++} -std=gnu++17 -g -Wall -Wno-unused -Werror -fsanitize=address,undefined -I"$t" -I../include -I../../AnathemaWiFi/include test_crowd.cpp -o "$t/test_crowd"
timeout 60 "$t/test_crowd"
[ "$2" = mutants ] || exit 0
i=0 missed=0
while IFS='|' read -r what edit; do i=$((i + 1)); mkdir -p "$t/c$i"; v=SRC f=$S; case $edit in H:*) v=HDR f=$H ;; esac; perl -0pe "${edit#H:}" "$f" > "$t/c$i/m.cpp"
	cmp -s "$f" "$t/c$i/m.cpp" && { echo "VOID $i: $what changes nothing"; missed=$((missed + 1)); continue; }
	if env $v="$t/c$i/m.cpp" bash ./test_crowd.sh "$t/c$i" > "$t/c$i/log" 2>&1; then echo "MISSED $i: $what"; missed=$((missed + 1)); else echo "caught $i: $what: $(grep -m1 'crowd: \|rror' "$t/c$i/log" | cut -c1-110)"; fi
done <<'M'
24 places, as it once was|H:s/kMaxBss = 128/kMaxBss = 24/
a full list gives up its first place|s/(\tif \(!b\)\n\t\t)b = placeForBss\(\);/$1b = &bss[bssSeen < kMaxBss ? bssSeen : 0];/
the joined one may go too|s/memcmp\(bss\[i\]\.r\.bssid, joinBssid, 6\) && //
the latest goes instead of the oldest|s/bss\[i\]\.seen < b->seen/bss[i].seen > b->seen/
heard again does not count|s/(b = placeForBss\(\);\n)\tb->seen = \+\+bssSeen;/$1\tif (!b->seen) b->seen = ++bssSeen;/
a network that fell out is not put back|s/if \(!b && memcmp\(p.bssid/if (0 \&\& memcmp(p.bssid/
put back without its name|s/b->ies\[1\] = p.ssidLen;/;/
put back without its protection|s/if \(rsnLen > 2 &&/if (0 \&\&/
the beacon heard later is not used|s/if \(b->thin && /if (0 \&\& /
another network's beacon is used|s/ && !memcmp\(beacon.frame \+ 16, joinBssid, 6\)\) \{/) {/
the one about to be joined can fall out again|s/\tif \(b\)\n\t\tb->seen = \+\+bssSeen;/\tif (b) b->seen = 0;/
macOS is told the strength it is not to see|s/\(BeaconMetaData \*\)buf, told,/(BeaconMetaData *)buf, r,/
our own list takes the strength made for macOS|s/(told.rssi = back.shown[^\n]*\n)/$1\tb->r.rssi = told.rssi;\n/
thrown out ones are not counted|s/\tbssLost\+\+;\n//
M
echo "$i mutants, $missed missed"; [ $missed = 0 ]
