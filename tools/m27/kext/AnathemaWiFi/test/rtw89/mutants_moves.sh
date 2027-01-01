#!/bin/bash
# mutants_moves.sh: each rule about going to another channel with the access point taken out once; test_wpa3 with MOVES=1 must notice every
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
run() { MOVES=1 STOP=1 ASAN_OPTIONS=detect_leaks=0:quarantine_size_mb=8 judge "$1" "$d/log" 400 "$d/m"; }
try() {         # FILE, WHAT, the text (once in it), what it becomes
	F=$3 perl -0777 -ne 'BEGIN { $f = $ENV{F} } $n = () = /\Q$f\E/g; exit($n != 1)' "$1" || { echo "mutants_moves: '$3' is not once in $1"; bad=1; return; }
	n=$((n + 1)); [ $n -ge "${FROM:-1}" ] || [ "$2" = "${ALSO:-}" ] || return 0     # (a list that was cut short goes on from there)
	ran=$((ran + 1))
	F=$3 T=$4 perl -0777 -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t' "$1" > "$d/$1"
	if build "$1"; then run "$2" || bad=1; [ -z "${SAY:-}" ] || echo "$2: $SEEN"; else echo "does not build: $2"; bad=1; fi
	cp "$1" "$d/$1"
	case $1 in *.c) build "$1" ;; esac              # (the other one is compiled anew each time anyway)
}
S=src/rtw89/rtw89_sta.c; B=src/rtw89/Rtw89Backend.cpp
build $S && build $B || exit 1
run nothing > "$r/control"
[ "$(cat "$r/control")" = 'NOT caught: nothing' ] || { echo "mutants_moves: the unchanged driver fails"; cat "$r/control"; tail -3 "$d/log"; exit 1; }
# (the changes to the station first: the backend's object stays as it is)
try $S 'EAPOL before the proof' 'if (S.hold && !(S.met && ' 'if (S.hold && !(S.met || '
try $S 'data before the proof' '	S.ap.heard = true;
	S.met = true;' '	S.ap.heard = true;
	S.met = true; hold_end();'
try $S 'a farewell where nobody was heard' 'reason = 0;				/* nobody' ';				/* nobody'
try $S 'no wider than 20 MHz afterwards' 'if (n.mhz > 20)' 'if (false)'
try $S 'nobody has to prove anything' 'if (!S.pmf.on || !S.pmf.keyed)
		return 0;
	S.sa.unknown = false;' 'return 0;'
try $S 'the card itself is not silenced' '	rtw_silence(S.hw, true, &S.were);' ''
try $S 'the card stays silenced' 'rtw_silence(S.hw, false, &S.were);' ';'
try $S 'what the card has goes out in the silence' '	card_drop();						/* what it still' '	/* what it still'
try $S 'a missing proof is told as a lost link' 'if (S.ev.forgotten && !S.moving)' 'if (S.ev.forgotten)'
try $S 'what waited never goes out' '		S.moving = S.met = false;
		hold_end();' '		S.moving = S.met = false;'
try $S 'the question waits until the end of the move' 'if (S.hold && !S.met) {' 'if (S.hold) {'
try $B 'it always leaves' '&& followAp()) {' '&& false) {'
try $B 'any name there' 'bool hidden = !name || !name[1], same' 'bool hidden = true, same'
try $B 'any network there' 'if (!same) {
		moveOther' 'if (false) {
		moveOther'
try $B 'how it protects is not compared' '{ 48, 244 };' '{ 244, 244 };'
try $B 'a beacon of another channel counts there' 'if (!ch || channelNamed(ies, len) != ch)' 'if (!ch)'
try $B 'a missing proof is good enough' 'r = r > 0 ? 0 : -1;' 'r = 0;'
try $B 'it listens for long' 'kMoveHearMs = 2000' 'kMoveHearMs = 9000'
try $B 'moves without end' ' < 60000) {' ' < 0) {'
try $B 'never more than three moves' ' < 60000) {' ' < 600000) {'
try $B 'one far ahead counts' 'if (in > kMoveAheadMs)' 'if (false)'
try $B 'one from the next channel counts' 'if (on && on != cur->r.channel)' 'if (false)'
try $B 'the last one counts' 'const bool first = !csaChannel, ' 'const bool first = true, '
try $B 'silence wanted, but it goes on sending' 'const bool quiet = csaQuiet;' 'const bool quiet = false;'
try $B 'a farewell when a radar is found during a move' '		csaQuiet = true;                /*' '		/*'
try $B 'silent as long as it is told' 'csaLeave = p.csaQuiet && in > kQuietMaxMs;' 'csaLeave = false;'
try $B 'silence prolonged again and again' ' || then > csaAt + kQuietLateMs' ''
try $B 'silence for one channel, then for another' ' || p.csaChannel != csaChannel || then' ' || then'
try $B 'a radar found later is no reason to be quiet' 'if (csaLeave)
			return false;' ''
try $B 'a leave waits until it has listened' 'nowMs() < end && up && !joinCancelled(); )' 'nowMs() < end && up; )'
try $B 'no answer to a group key before the move' '		if ((got & EV_EAPOL) && !externalSupplicant)
			rekey();
' ''
[ $bad = 0 ] && [ "${ran:-0}" -gt 0 ] && echo "rtw89 mutants_moves, RTL${CARD}E: ${ran:-0} of ${ran:-0} caught, of $n in the list"
exit $bad
