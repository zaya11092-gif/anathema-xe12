#!/bin/bash
# mutants_ask_iwl.sh: each part of asking a silent access point (IwlBackend.cpp, askAp) taken out once; test/host/test_ask_iwl must
# notice every time. From run.sh: OBJS (the driver's C objects), INC (the forwarding headers). SAY=1: by what
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
B=src/iwl/IwlBackend.cpp; bad=0; n=0
try() {         # WHAT, the text (once in the file), what it becomes
	F=$2 perl -0777 -ne 'BEGIN { $f = $ENV{F} } $n = () = /\Q$f\E/g; exit($n != 1)' $B || { echo "mutants_ask_iwl: '$2' is not in $B once"; bad=1; return; }
	F=$2 T=$3 perl -0777 -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t' $B > "$t/$B"
	n=$((n + 1))
	if ! clang++ -std=gnu++17 -O1 -w -fsanitize=address,undefined -fno-access-control -I"$INC" -I"$t/src/crypto" -I"$t/src/iwl" "$t/test/host/test_ask_iwl.cpp" $OBJS -o "$t/m"; then echo "does not compile: $1"; bad=1
	elif ASAN_OPTIONS=detect_leaks=0 judge "$1" "$t/out" 300 "$t/m"; then [ -z "$SAY" ] || echo "$1: $SEEN"
	else bad=1; fi
}
try 'left at the first report, as before' '			post(EV_SILENT);' '			{ deauthReason = 4; post(EV_DEAUTH); }'
try 'never asked, the 8 s watch alone' '			post(EV_SILENT);' '			;'
try 'left without a time to answer' ' && askFrom && nowMs() - askFrom >= kAskLeastMs' ''
try 'given up too late' 'kAskMostMs = 4000' 'kAskMostMs = 6000'
try 'given up too early' 'kAskMostMs = 4000' 'kAskMostMs = 2300'
try 'no question goes out' '	sendProbe();     ' '	'
try 'asked without a pause' '	askAt = nowMs() + kAskEveryMs;' '	askAt = 1;'
try 'asked again at every report' '		askFrom = 0;    ' '		askFrom = askAt = 0;    '
try 'its answer does not count' '	if (lastBeaconMs != askedSince) {' '	if (false) {'
try 'a farewell into the silence' 'silent);
		asking = false;
		doDisconnect(4 /* inactivity */, false);' 'silent);
		asking = false;
		doDisconnect(4 /* inactivity */, true);'
# what else shows that it lives (../src/mlme/ap_life.h): only what it alone can have sent
try 'its data shows nothing' '			lastBeaconMs = now;' '			;'
try 'data to everybody counts' '		if (!(f[4] & 1)) {
			anx_clear4_keyed(&clear4);
			lastBeaconMs = now;
		}' '		if (!(f[4] & 1))
			anx_clear4_keyed(&clear4);
		lastBeaconMs = now;'
try 'data in clear counts while the keys are agreed on' 'else if (openNet && !(f[4] & 1))' 'else if (!keysSet && !(f[4] & 1))'
try 'data in clear counts, and what passes only as a message 3' 'else if (openNet && !(f[4] & 1))' 'else if (!(f[4] & 1))'
try 'on an open network data shows nothing' '		lastBeaconMs = nowMs();         /* no keys at all' '		;	/* no keys at all'
try 'on an open network data to everybody counts' 'else if (openNet && !(f[4] & 1))' 'else if (openNet)'
try 'a replayed frame counts' '		if (lost)
			post(EV_NUMBERS);' '		if (!(f[4] & 1)) lastBeaconMs = now;
		if (lost)
			post(EV_NUMBERS);'
try 'what passes as a message 3 in clear counts' '		stats.dropClear++;
		return;
	}' '		stats.dropClear++;
		return;
	}
	if (!(fc & 0x4000) && keysSet) lastBeaconMs = nowMs();'
[ $bad = 0 ] && echo "mutants_ask_iwl: all $n caught"
exit $bad
