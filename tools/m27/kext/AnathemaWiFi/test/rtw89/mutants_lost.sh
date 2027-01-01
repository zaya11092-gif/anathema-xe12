#!/bin/bash
# mutants_lost.sh: each rule about lost release reports, slow links and a leave in the middle of a join taken out once; test_sending must notice every time
# (or test_radio, for the rules about a new start).
# Called by run.sh: O and OBJ, its objects, CARD, RTW89_FW
cd "$(dirname "$0")/../.." || exit 1
. test/judge.sh
r=$(mktemp -d); trap 'rm -rf "$r"' EXIT; d=$r/AnathemaWiFi; bad=0; n=0
mkdir -p "$d/test"; cp -r ../shared "$r/"; cp -r include src "$d/"; cp -r test/rtw89 test/host "$d/test/"; sh "$d/test/host/forward.sh" "$d/inc"
F="-DRTW_HOST_MMIO -std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment,shift-base,function -fno-strict-aliasing -I$d/src/rtw89/include"
try() {         # FILE, WHAT, the text, what it becomes, [the test: sending, its part on message 4 alone, or radio]
	local t=${5:-sending} c=sending_card part=; [ $t != message4 ] || { t=sending; part=1; }; [ $t = sending ] || c=sleeping_card
	grep -qF -- "$3" "$1" || { echo "mutants_lost: '$3' is not in $1"; bad=1; return; }
	F=$3 T=$4 perl -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t if $i >= 0 && !$d++' "$1" > "$d/$1"
	n=$((n + 1))
	nice -n 39 clang $F -DCARD_$CARD -c "$d/test/rtw89/$c.c" -o "$d/card.o" &&
	nice -n 39 clang++ -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-access-control -DCARD_$CARD -I"$O" -I"$d/inc" -I"$d/src/iwl" -c "$d/test/rtw89/test_$t.cpp" -o "$d/t.o" &&
	nice -n 39 clang++ -fsanitize=address,undefined $OBJ "$O/bss_params.o" "$d/card.o" "$d/t.o" -lpthread -o "$d/m" ||
	    { echo "does not build: $2"; bad=1; }
	KEYS=50 ASAN_OPTIONS=detect_leaks=0 judge "$2" "$d/log" 200 env ${part:+MESSAGE4=1} "$d/m" || bad=1
	[ -z "${SAY:-}" ] || echo "$2: $SEEN"
	cp "$1" "$d/$1"
}
S=src/rtw89/rtw89_sta.c; B=src/rtw89/Rtw89Backend.cpp; R=src/wpa/rx_rules.h
# nothing taken out: it must pass, or whatever fails below proves nothing
try $S 'nothing' 'static bool leave(int reason)' 'static bool leave(int reason)' > "$r/control"
grep -q '^NOT caught: nothing$' "$r/control" && n=0 bad=0 || { echo "mutants_lost: the unchanged driver fails too"; exit 1; }
# message 4 lost: message 3 comes again in clear. Quick, so with each card
A=message4
try $S 'message 3 in clear is dropped' 'if (message3_again(s))' 'if (false)' $A
try $S 'its answer goes under the key' 'S.secure && anx_clear4_tx(&S.clear4, eth + 14, len - 14)' 'false' $A
try $S 'any answer leaves in clear' 'S.secure && anx_clear4_tx(&S.clear4, eth + 14, len - 14)' 'S.secure && S.clear4.asked' $A
try $S 'its answer behind a scan goes under the key' 'clear ? RTW_TX_CTRL_IN_CLEAR : 0' '0' $A
try $B 'the keys are put in again' 'have.set = true;' '' $A
try $R 'a data frame in clear' 'eth[12] != 0x88 || eth[13] != 0x8e ||' '' $A
try $S 'from another sender' 'S.state < IEEE80211_STA_AUTH || !ether_addr_equal(h->addr2, S.sta->addr)' 'S.state < IEEE80211_STA_AUTH' $A
try $S 'from another network' 'memcpy(eth + 6, h->addr3, 6);' 'memcpy(eth + 6, S.sta->addr, 6);' $A
try $S 'one to all' 'memcpy(eth, h->addr1, 6);' 'memcpy(eth, S.vif->addr, 6);' $A
try $S 'one in an A-MSDU' '|| (ieee80211_is_data_qos(h->frame_control) && (s->data[24] & 0x80)) ||' '||' $A
try $R 'any key message in clear' '(p[5] & 0x01) != 0x01 || (p[6] & 0xc8) != 0xc8' 'false' $A
try $R 'any EAPOL frame in clear' 'p[1] != 3 || (p[5] & 0x01)' '(p[5] & 0x01)' $A
try $S 'a short one' 's->len < hl + 8 + 99' 's->len < hl + 8 + 90' $A
try $R 'in clear when the access point has the key' 'c->keyed || len < 14 + 99' 'len < 14 + 99' $A
try $S 'the use of the key is not noted' 'anx_clear4_keyed(&S.clear4);' ';' $A
L='LOG("EAPOL-Key from the AP while up (%zu bytes): events 0x%x", inLen, ev);'
try $B 'one with a wrong MIC is answered' "$L" 'if (ev & ANX_WPA_EV_BAD_MIC) ev |= ANX_WPA_EV_SEND;' $A
try $B 'one with a wrong MIC ends the link' "$L" 'if (ev & ANX_WPA_EV_BAD_MIC) ev |= ANX_WPA_EV_BAD_IE;' $A
soon=$'the answer goes all the same */\n'
try $B 'the access point has its answer before the group key is in' "$soon" "$soon"$'\tif (ev & ANX_WPA_EV_SEND) { sendEapol(out, outLen); ev &= ~ANX_WPA_EV_SEND; }\n' $A
try $S 'nobody waits until the card has the group key' '!pairwise && rtw_address_speaks() && !card_done(since)' 'false' $A
try $S 'a silent card swallows the answer to a group key' ': no answer to a new group key\n");' ': no answer to a new group key\n"), S.dead = true;' $A
try $S 'the next link has the last one'"'"'s key' 'anx_clear4_reset(&S.clear4);' ';' $A
[ -z "${MESSAGE4:-}" ] || { [ $bad = 0 ] && echo "rtw89 mutants_lost, message 4, RTL${CARD}E: $n of $n caught"; exit $bad; }
if [ $CARD = 8852A ]; then		# this card's own: it leaves the CCMP header to the driver. (The rest is the same code for both cards)
	try $S 'no CCMP header' 'if (key && key->flags & IEEE80211_KEY_FLAG_GENERATE_IV)' 'if (false)'
	try $S 'the CCMP header without its bit' '0x20 | key->keyidx << 6' 'key->keyidx << 6'
	[ $bad = 0 ] && echo "rtw89 mutants_lost, RTL8852AE: $n of $n caught"
	exit $bad
fi
try $S 'lost reports are waited for' '++S.wait.idle >= SETTLE / 10' 'false'
try $S 'the card is not asked' '!rtw_tx_idle(S.hw)' 'false'
try $S 'nothing is thrown away on leaving' '(card_drop(), !card_empty())' 'true'
try $B 'nothing is thrown away for a new key' '(rtw_sta_drop(), txDrained(500))' 'false'
try $B 'half a second is all a new key gets' 'txDrained(2000)' 'txDrained(300)'
try $B 'what stays counts as gone' '(rtw_sta_drop(), txDrained(500))' '(txDrained(500), true)'
try $S 'full rings stay full' 'if (++S.look.idle < 2)' 'if (true)'
try $S 'a card that keeps its frames goes on' 'S.look.still == STUCK + 3' 'false'
try $S 'the queue gets as long as it likes' 'S.in_flight >= S.meter.limit' 'false'
try $S 'nobody goes on once there is room' 'if (S.capped && S.in_flight < S.meter.limit && !S.stopped)' 'if (false)'
try $S 'what waits goes out under the old key' 'S.changing = S.joined;' ''
try $B 'nobody looks for the card while it scans' 'rtw_sta_still_there();' ';'
try $B 'a new start waits for the end of a scan' 'if (!got && rightAgain())' 'if (false)' radio
try $B 'a new start whenever the driver wants one' '|| !deaf.restartRight(nowMs())' '' radio
try $B 'the handshake goes on after a leave' 'if (joinCancelled()) {          /* ctlLoop()' 'if (false) {          /* ctlLoop()'
try $B 'a join right behind a leave is refused' 'req != REQ_NONE && req != REQ_DISCONNECT' 'req != REQ_NONE'
try $B 'the old link ends in the name of the new join' 'state != kLinkDown || !joinWaits()' 'true'
try $B 'the old join fails in the name of the new one' 'else if (e && !joinWaits())' 'else if (e)'
try $B 'the leave before the join is forgotten' 'leaveFirst = req == REQ_DISCONNECT' 'leaveFirst = false'
try $B 'the handshake swallows the next request' 'if (req != REQ_NONE)            /* its event' 'if (false)            /* its event'
[ $bad = 0 ] && echo "rtw89 mutants_lost: $n of $n caught"
exit $bad
