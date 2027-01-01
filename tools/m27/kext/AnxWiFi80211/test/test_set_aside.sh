#!/bin/bash
# Access points that don't finish the handshake (anx_set_aside.h): the controller's own join, leave and link code, taken out of the source.
# test_set_aside.sh FOLDER [COMPILER FLAGS]; test_set_aside.sh FOLDER mutants: each part of the rule taken out, which it must notice.
# SRC, HDR, SETASIDE, BACKEND=FILE: another AnxWiFiController.cpp, .h, anx_set_aside.h, wifi_backend.h. SPDX-License-Identifier: BSD-3-Clause
set -e; cd "$(dirname "$0")"; t=$1; shift; mkdir -p "$t"; H=${HDR:-../include/AnxWiFiController.h}
S=${SRC:-../src/AnxWiFiController.cpp} R=${SETASIDE:-../include/anx_set_aside.h} W=${BACKEND:-../../AnathemaWiFi/include/wifi_backend.h}
body() { awk -v f="AnxWiFiController::$1(" 'index($0, f) && !/^\t/ {on=1} on {print} on && /^}/ {n++; exit} END {exit !n}' "$S"; }
build() {
	{ body findBss; body placeForBss; body keepJoined; body onScanResult; body joinBegins; body setAside; body onLink; body postJoinFailure
	  body joinTimeoutGated; body reqAssociate; body reqLeave; } > "$t/aside.inc"
	awk '/^\tstruct Bss \{/ {on=1} on && /kMaxBss =|bssSeen|bssLost|^\t\t|^\tstruct|^\t};/ {print} /kMaxBss =/ {n++} /Bss \*bss/ {exit} END {exit !n}' "$H" > "$t/aside_list.inc"
	mkdir -p "$t/h"; cp "$R" "$t/h/anx_set_aside.h"; cp "$W" "$t/h/wifi_backend.h"; cp ../include/{join_key,anx_beacon,anx_back_to_strong,anx_join_trace,anx_station_mac,apple80211_types}.h "$t/h/"
	${CXX:-clang++} -std=gnu++20 -Wall -Wno-unused -Werror "$@" -I"$t" -I"$t/h" -I../include -I../../AnathemaWiFi/include test_set_aside.cpp -o "$t/test_set_aside"
}
if [ "$1" = mutants ]; then
	. ../../AnathemaWiFi/test/judge.sh; NOTICED="$NOTICED|^aside: .*: line "
	n=0 bad=0 S0=$S R0=$R W0=$W; F="-g -fsanitize=address,undefined"; mkdir -p "$t/a"; t=$t/a
	build $F; "$t/test_set_aside" || { echo "fails without a mutant"; exit 1; }
	while IFS='|' read -r what file edit; do
		n=$((n + 1)) S=$S0 R=$R0 W=$W0; case $file in R) f=$R0 ;; W) f=$W0 ;; *) f=$S0 ;; esac
		perl -0pe "$edit" "$f" > "$t/mut"; cmp -s "$f" "$t/mut" && { echo "changes nothing: $what"; bad=1; continue; }
		case $file in R) R=$t/mut ;; W) W=$t/mut ;; *) S=$t/mut ;; esac
		build $F > "$t/out" 2>&1 || { echo "does not build: $what"; bad=1; continue; }
		if judge "$what" "$t/out" 60 "$t/test_set_aside"; then echo "caught: $what: $SEEN"; else bad=1; fi
	done <<'M'
nothing is remembered, as it was|R|s/(bool passOver\([^\n]*\n\t\{\n)/$1\t\treturn false;\n/
five seconds for a handshake|W|s/kWiFiHandshakeMs = 10000/kWiFiHandshakeMs = 5000/
the only one is passed over too|R|s/\t\tfor \(auto &y : e\)       \/\* none is left/\t\treturn x->passed = true;\n$&/
all of them stay set aside|R|s/y\.untilMs = now;/;/
again and again|R|s/ \|\| x->passed\)/)/
never again after the first time|R|s/\t\t\t\t\tx\.passed = false;/\t\t\t\t\t(void)x;/;s/\t\tx->passed = false;\n//
a wrong password is held against the right one|R|s/ && x\.key == w\.key//
a finished handshake clears nothing|R|s/\t\t\t\tx\.times = 0;/\t\t\t\t;/
the time never grows|R|s/untilMs = now \+ waitMs\(x->times\)/untilMs = now + kFirstMs/
the count is never forgotten|R|s/now >= x->untilMs \+ kForgetMs/false/
ten seconds, as in wpa_supplicant|R|s/kFirstMs = 60000/kFirstMs = 10000/
one not heard for long counts|R|s/ \|\| now - bss\[i\]\.heardMs > kHeardMs//
one made of a join alone counts|R|s/ \|\| !bss\[i\]\.heardMs \|\| now - bss\[i\]\.heardMs > kHeardMs/ || now - bss[i].heardMs > now/
other names count|R|s/bss\[i\]\.r\.ssidLen != w\.nameLen \|\| memcmp\(bss\[i\]\.r\.ssid, w\.name, w\.nameLen\) \|\| //
other protection counts|R|s/ \|\| !\(bss\[i\]\.r\.security & p\.security\)//
an own fault of the card counts|R|s/reason <= 0 && reason != anxwifi::kWiFiErrTimeout && reason != anxwifi::kWiFiErrAuth/false/
the card's time limit does not count|R|s/ && reason != anxwifi::kWiFiErrTimeout//
a short try of macOS counts|R|s/: now - began < kFullTryMs/: false/
the rest of a round counts as a full try|R|s/kFullTryMs = 8000/kFullTryMs = 5000/
macOS's end of the join does not count|S|s/\tsetAside\(false, 0\);\n/\t;\n/
the card's end does not count|S|s/\t\t\tsetAside\(true, reason\);\n//
the answer comes before the request returns|S|s/joinTimer->setTimeoutMS\(20\);[^\n]*/joinTimeoutGated();/
the card is told to leave what it never joined|S|s/\tif \(passing && phase == kJoining\) \{     \/\*/\tif (false) { \/*/
a move goes to one set aside|S|s/silent = aside\.has\(r\.bssid, clockMs\(\)\)/silent = false/
the end of one that Wi-Fi off ended long ago counts|S|s/if \(!passing && \(phase == kJoining \|\| phase == kAssociated\)\)[^\n]*\n\t//
sleep does not count|S|s/clockMs\(\)/uptimeMs()/g
an older password keeps from a move|R|s/ && x\.key == now_\.key && sameName\(x, now_\)//
a finished handshake is not told|S|s/aside\.up\(state == kLinkUp\)/aside.up(false)/
M
	[ $bad = 0 ] && echo "aside: $n of $n mutants caught"; exit $bad
fi
build "$@"; "$t/test_set_aside"
