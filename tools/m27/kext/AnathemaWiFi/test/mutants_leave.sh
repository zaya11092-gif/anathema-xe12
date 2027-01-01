#!/bin/bash
# mutants_leave.sh: what notices a leave during the key handshake, taken out of each maker's driver once; test_leave_{iwl,mt76,qwx} must
# notice every time. From test/run.sh: OI, OM, OQ (the C objects of the makers). ONLY='some words' of a name; MAKERS=mt76 one maker
cd "$(dirname "$0")/.." || exit 1
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
sh "$t/test/host/forward.sh" "$d/inc"
bad=0
run() {         # MAKER; 2: it does not compile
	case $1 in iwl) O=$OI a=AX210 ;; mt76) O=$OM a= ;; qwx) O=$OQ a= ;; esac
	(cd "$t" && nice -n 39 clang++ -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-access-control -I"$d/inc" -Isrc/crypto -Isrc/$1 \
		test/host/test_leave_$1.cpp $O -o "$d/m") 2> "$d/err" || return 2
	ASAN_OPTIONS=detect_leaks=0 timeout "${LIMIT:-600}" nice -n 39 "$d/m" $a > "$d/out" 2>&1; r=$?
	[ $r != 124 ] || return 3               # time ran out: says nothing
	[ $r = 0 ] || return 1
}
try() {         # MAKER, FILE, WHAT, what has to be said, the text, what it becomes
	case "$1: $3" in *"${ONLY:-}"*) ;; *) return ;; esac
	[ "$(F=$5 perl -0777 -ne 'print scalar(() = /\Q$ENV{F}\E/g)' "$2")" = 1 ] || { echo "mutants_leave: '$5' is not once in $2"; bad=1; return; }
	F=$5 T=$6 perl -0777 -pe 's/\Q$ENV{F}\E/$ENV{T}/' "$2" > "$t/$2"
	run "$1"
	case $? in
	1) if grep -aq "FAIL.*$4" "$d/out"; then echo "caught: $1: $3: $(grep -am1 "FAIL.*$4" "$d/out" | cut -c1-110)"
	   else echo "NOT caught for its reason: $1: $3: $(tail -1 "$d/out")"; bad=1; fi ;;
	0) echo "NOT caught: $1: $3"; bad=1 ;;
	3) echo "NO ANSWER in time: $1: $3"; bad=1 ;;
	*) echo "does not compile: $1: $3"; grep -m3 error "$d/err"; bad=1 ;;
	esac
	cp "$2" "$t/$2"
}
for m in ${MAKERS:-iwl:Iwl mt76:Mt76 qwx:Qwx}; do
	case $m in iwl) m=iwl:Iwl ;; mt76) m=mt76:Mt76 ;; qwx) m=qwx:Qwx ;; esac	# test/run.sh hands its own MAKERS on: names only
	f=src/${m%:*}/${m#*:}Backend.cpp m=${m%:*}
	run $m || { echo "mutants_leave: the unchanged $m driver fails"; grep -am3 "error\|FAIL" "$d/err" "$d/out"; exit 1; }
	bye='doDisconnect(up ? 3 /* leaving */ : 1, up)'; [ $m != iwl ] || bye='doDisconnect(3 /* leaving */, true)'
	wait='&& !wpa.done && !joinCancelled()) {' on='&& !wpa.done) {'; [ $m != qwx ] || { wait='while (!joinCancelled()) {' on='while (true) {'; }
	try $m $f 'the wait for the keys goes on after a leave' 'the next join begins after' "$wait" "$on"
	try $m $f 'a leave that comes with message 3 is not seen' '"joined" is said' 'if (joinCancelled()) {  /* also one' 'if (!wpa.done && joinCancelled()) {  /* also one'
	try $m $f 'the link is only said to be gone' 'farewells to the access point' "$bye;
		return up ?" 'setLink(kLinkDown, 3);
		return up ?'
	try $m $f 'a join right behind the leave is refused' 'the next join is refused' 'if (req != REQ_NONE && req != REQ_DISCONNECT) {' 'if (req != REQ_NONE) {'
	try $m $f 'the old end is told after the new join was taken' '"gone" is said' 'bool r = req == REQ_JOIN;' 'bool r = false;'
	try $m $f 'the leave a join took the place of is left out' '"gone" is said' 'leaveFirst = req == REQ_DISCONNECT;' 'leaveFirst = false;'
done
[ $bad = 0 ] && echo "mutants_leave: ok"
exit $bad
