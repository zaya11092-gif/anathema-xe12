#!/bin/bash
# mutants_btm.sh iwl|mt76|qwx|rtw89: each part of 802.11v in that backend taken out once; the cases of BTM=1 (host/btm_cases.h, Intel's own in
# host/test_pmf_drv.cpp) must notice every time. OBJS: the objects the test links (rtw89: with its card's), DEFS: its -D and -I
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi; k=$1
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host test/rtw89 "$t/test/"; cp -r ../shared "$d/"
sh "$t/test/host/forward.sh" "$d/inc"
case $k in
iwl) B=src/iwl/IwlBackend.cpp T=test/host/test_pmf_drv.cpp P='pmfOn()' ;;
mt76) B=src/mt76/Mt76Backend.cpp T=test/host/test_wpa3_mt76.cpp P=pmf.on ;;
qwx) B=src/qwx/QwxBackend.cpp T=test/host/test_wpa3_qwx.cpp P=pmf.on ;;
rtw89) B=src/rtw89/Rtw89Backend.cpp T=test/rtw89/test_wpa3.cpp P=w3.protect ;;
esac
bad=0; n=0
build() { (cd "$t" && nice -n 39 clang++ -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-access-control -I"$d/inc" -Iinclude \
	-Isrc/crypto -Isrc/iwl "-Isrc/$k" $DEFS "$T" $OBJS -lpthread -o "$d/m") 2> "$d/err"; }
run() { BTM=1 ASAN_OPTIONS=detect_leaks=0 judge "$1" "$d/out" "${LIMIT:-300}" nice -n 39 "$d/m"; }
build && run nothing > "$d/said"; [ "$(cat "$d/said")" = 'NOT caught: nothing' ] && grep -q ok "$d/out" && ! grep -q 'not run' "$d/out" || {
	echo "mutants_btm $k: the unchanged driver fails, or did not run"; tail -3 "$d/err" "$d/said" "$d/out"; exit 1; }
try() {         # WHAT, then pairs: the text (of the backend), what it becomes
	local w=$1; shift
	case $w in *"${ONLY:-}"*) ;; *) return ;; esac
	n=$((n + 1))
	while [ $# -gt 1 ]; do
		F=$1 perl -0777 -ne 'BEGIN { $f = $ENV{F} } exit(index($_, $f) < 0)' "$t/$B" || { echo "mutants_btm $k: '$1' is not in $B"; bad=1; cp "$B" "$t/$B"; return; }
		F=$1 T=$2 perl -0777 -i -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t if $i >= 0' "$t/$B"; shift 2
	done
	if ! build; then echo "does not compile: $w"; grep -m3 error: "$d/err"; bad=1
	elif run "$w"; then echo "caught: $w: $SEEN"
	else bad=1; fi
	cp "$B" "$t/$B"
}
UP='linkState == kLinkUp && anxBtmFrame('
try 'announced though the front end does not follow' '	if (p.flags & kJoinMoves)
' ''
try 'never announced' 'if (p.flags & kJoinMoves)' 'if (false)'
try 'never passed up' "$UP" 'false && anxBtmFrame('
try 'passed up before there is a link' "$UP" 'anxBtmFrame('
try 'protected or not, the wrong way round' "len - 24, $P)" "len - 24, !($P))"
try 'the answer is never sent' 'if (got & EV_ACTION)' 'if (false)'
try 'nor is it when the farewell comes with it' 'if (got & EV_ACTION)' 'if ((got & EV_ACTION) && !(got & EV_REQUEST))'
try "the old link's answer on the new one" 'actionOut.drop();' '' ' | EV_ACTION);' ');'
try 'an answer without a link' 'if (!up || linkState != kLinkUp) return kWiFiErrNotUp;' 'if (!up) return kWiFiErrNotUp;'
try 'an answer of any length is taken' 'return ok ? kWiFiOK : kWiFiErrInval;' 'return kWiFiOK;'
if [ "$k" = iwl ]; then
	try 'the answer in clear' 'sendRobust(body, n, pmfOn())' 'sendRobust(body, n, false)'
	try 'sealed where nothing is' 'sendRobust(body, n, pmfOn())' 'sendRobust(body, n, true)'
	try 'the header says sealed where nothing is' '(uint8_t)(seal ? 0x40 : 0)' '0x40'
fi
echo "mutants_btm $k: $n faults, $([ $bad = 0 ] && echo all noticed || echo NOT all noticed)"
exit $bad
