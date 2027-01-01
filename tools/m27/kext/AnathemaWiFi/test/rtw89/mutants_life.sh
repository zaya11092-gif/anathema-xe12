#!/bin/bash
# mutants_life.sh: each part of telling a living access point from a dead one (src/mlme/ap_life.h) taken out once; test_wpa3 with LIFE=1 must notice every
# time. Called by run.sh: O and OBJ, its objects, CARD, RTW89_FW
cd "$(dirname "$0")/../.." || exit 1
. test/judge.sh
r=$(mktemp -d); trap 'rm -rf "$r"' EXIT; d=$r/AnathemaWiFi; bad=0; n=0
mkdir -p "$d/test"; cp -r ../shared "$r/"; cp -r include src "$d/"; cp -r test/rtw89 test/host "$d/test/"; sh "$d/test/host/forward.sh" "$d/inc"
F="-DRTW_HOST_MMIO -DCARD_$CARD -std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment,shift-base,function -fno-strict-aliasing -I$d/src/rtw89/include"
build() {       # FILE that has changed
	case $1 in
	*.c) nice -n 39 clang $F -c "$d/test/rtw89/sending_card.c" -o "$d/card.o" ;;
	*) nice -n 39 clang++ -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-access-control -DCARD_$CARD -I"$O" -I"$d/inc" -I"$d/src/iwl" -c "$d/test/rtw89/test_wpa3.cpp" -o "$d/t.o" ;;
	esac && { [ ! -e "$d/t.o" ] || nice -n 39 clang++ -fsanitize=address,undefined $OBJ "$O/bss_params.o" "$d/card.o" "$d/t.o" -lpthread -o "$d/m"; }
}
run() { LIFE=1 STOP=1 ASAN_OPTIONS=detect_leaks=0:quarantine_size_mb=8 judge "$1" "$d/log" 400 "$d/m"; }
try() {         # FILE, WHAT, the text (once in it), what it becomes
	F=$3 perl -0777 -ne 'BEGIN { $f = $ENV{F} } $n = () = /\Q$f\E/g; exit($n != 1)' "$1" || { echo "mutants_life: '$3' is not once in $1"; bad=1; return; }
	n=$((n + 1)); [ $n -ge "${FROM:-1}" ] || [ "$2" = "${ALSO:-}" ] || return 0     # (a list that was cut short goes on from there)
	ran=$((ran + 1))
	F=$3 T=$4 perl -0777 -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t' "$1" > "$d/$1"
	if build "$1"; then run "$2" || bad=1; [ -z "${SAY:-}" ] || echo "$2: $SEEN"; else echo "does not build: $2"; bad=1; fi
	cp "$1" "$d/$1"
	case $1 in *.c) build "$1" ;; esac              # (the other one is compiled anew each time anyway)
}
L=src/mlme/ap_life.h; S=src/rtw89/rtw89_sta.c; B=src/rtw89/Rtw89Backend.cpp
build $S && build $B || exit 1
run nothing > "$r/control"
[ "$(cat "$r/control")" = 'NOT caught: nothing' ] || { echo "mutants_life: the unchanged driver fails"; cat "$r/control"; tail -3 "$d/log"; exit 1; }
# (the changes to the station first: the backend's object stays as it is)
try $S 'nothing counts' '	S.ap.life = now_ms();' ''
try $S 'replayed data counts' '	} else {
		S.st.rx_replayed++;' '	} else {
		S.st.rx_replayed++; ap_lives();'
try $S 'data that could not be decrypted counts' 's->len < hl + 16) {
		S.st.rx_dropped++;' 's->len < hl + 16) {
		S.st.rx_dropped++; if (ieee80211_has_protected(h->frame_control) && !(h->addr1[0] & 1)) ap_lives();'
try $S 'group addressed data counts' '		if (!group)
			ap_lives();' '		ap_lives();'
try $S 'data in clear counts on a network with keys' '			S.st.rx_clear++;' '			S.st.rx_clear++, ap_lives();'
try $S 'replayed management frames count' '			S.st.rx_replayed++;
			return false;' '			S.st.rx_replayed++; ap_lives();
			return false;'
try $S 'management frames that could not be decrypted count' '			S.st.rx_dropped++;
			return false;
		}
		if (!anx_ccmp_replay_check(' '			S.st.rx_dropped++; ap_lives();
			return false;
		}
		if (!anx_ccmp_replay_check('
try $S 'protected management frames do not count' '		ap_lives();
		memmove(' '		memmove('
try $S 'any frame with its address counts' '	if ((fc & IEEE80211_FCTL_FTYPE) == IEEE80211_FTYPE_CTL) {
		if ((fc & IEEE80211_FCTL_STYPE) == 0x0080' '	if (S.joined && ether_addr_equal(h->addr2, S.sta->addr))
		ap_lives();
	if ((fc & IEEE80211_FCTL_FTYPE) == IEEE80211_FTYPE_CTL) {
		if ((fc & IEEE80211_FCTL_STYPE) == 0x0080'
try $S 'a card that reports nothing believes any frame, as before' '(!S.secure || ieee80211_is_beacon(fc) || ieee80211_is_probe_resp(fc))' 'true'
try $S 'the life of the link before is kept' '	S.ap.life = 0;
' '
'
try $S 'what came in clear while the keys were agreed on is kept' 'if (pairwise && !S.secure)' 'if (false)'
try $S 'its beacons are not heard' $'\t\tS.ap.heard = true;' '		;'
try $B 'left without a look at the data' 'if (apAlive(life, apLifeFrom, now)) {' 'if (false) {'
try $B 'the next round is never set' '		apAskAt = apAskNext(life, now);' ''
try $B 'the next round never comes' ' || (apAskAt && nowMs() >= apAskAt)))' '))'
try $B 'asked on although the beacons are back' 'if (again && (waitEvents(EV_AP_SEEN, 0) & EV_AP_SEEN)) {' 'if (false) {'
try $B 'the questions outlive the link' '	apAskAt = apLifeFrom = 0;' ''
try $B 'what came before a scan without an end counts' 'if (apAlive(life, apLifeFrom, now)) {' 'if (apAlive(life, 0, now)) {'
try $B 'data does not end a round' 'i < kApAsks && apLife() <= t0' 'i < kApAsks'
try $L 'a dead one is kept too long' 'kApSilentMs = 5800' 'kApSilentMs = 9000'
try $L 'given up too early' 'kApSilentMs = 5800' 'kApSilentMs = 3000'
try $L 'the last round waits for its second' 'last < now + 1000 ? last : now + 1000' 'now + 1000'
[ $bad = 0 ] && [ "${ran:-0}" -gt 0 ] && echo "rtw89 mutants_life, RTL${CARD}E: ${ran:-0} of ${ran:-0} caught, of $n in the list"
exit $bad
