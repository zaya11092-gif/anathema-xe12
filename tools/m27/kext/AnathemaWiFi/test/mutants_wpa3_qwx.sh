#!/bin/bash
# mutants_wpa3_qwx.sh: each part of WPA3 and of protected management frames in the Qualcomm driver taken out once; test/host/test_wpa3_qwx
# (qwx.c: test_mgmt_qwx) must notice every time. From test/run.sh: OBJS (the C objects), INC (the forwarding headers), NOINC.
# PART=1/4 does a quarter of them, ONLY='some words' those with these words in their name
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
B=src/qwx/QwxBackend.cpp Q=src/qwx/qwx.c J=src/wpa/wpa3_join.h
sh "$t/test/host/forward.sh" "$d/inc"
# the first failure ends a run, but says what it was
sed -i 's/if (getenv("STOP")) { fflush(stdout); _exit(1); } \(printf.*putchar(.\\n.);\)/\1 if (getenv("STOP")) { fflush(stdout); _exit(1); }/' "$t/test/host/wpa3_ap.h"
bad=0; n=0; part=${PART:-1/1}; H= HO=
build() {       # FILE that has changed
	case $1 in
	*qwx.c) nice -n 39 clang -std=gnu11 -g -fsanitize=address,undefined -fno-sanitize=alignment -O1 -w -ffunction-sections -fdata-sections -I"$NOINC" -I"$t/src/qwx" \
			"$t/test/host/test_mgmt_qwx.c" -no-pie -Wl,--gc-sections -Wl,--unresolved-symbols=ignore-all $H $HO -o "$d/m" 2> "$d/err" || return 1 ;;
	*) (cd "$t" && nice -n 39 clang++ -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-access-control $H -I"$d/inc" -Isrc/crypto -Isrc/qwx \
			test/host/test_wpa3_qwx.cpp $OBJS $HO -o "$d/m") 2> "$d/err" || return 1 ;;
	esac
}
run() { STOP=1 ASAN_OPTIONS=detect_leaks=0 judge "$1" "$d/out" "${LIMIT:-400}" nice -n 39 "$d/m"; }
for f in $Q $B; do
	build "$f" && run nothing > "$d/said"; [ "$(cat "$d/said")" = 'NOT caught: nothing' ] || { echo "mutants_wpa3_qwx: the unchanged driver fails"; tail -3 "$d/err" "$d/said" "$d/out"; exit 1; }
done
try() {         # FILE, WHAT, the text, what it becomes
	F=$3 perl -0777 -ne 'BEGIN { $f = $ENV{F} } exit(index($_, $f) < 0)' "$1" || { echo "mutants_wpa3_qwx: '$3' is not in $1"; bad=1; return; }
	case $2 in *"${ONLY:-}"*) ;; *) return ;; esac
	n=$((n + 1)); [ $((n % ${part#*/})) = $((${part%/*} - 1)) ] || return
	F=$3 T=$4 perl -0777 -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t if $i >= 0' "$1" > "$t/$1"
	hang "$2" "$d"
	if ! build "$1"; then echo "does not compile: $2"; head -3 "$d/err"; bad=1
	elif run "$2"; then echo "caught: $2: $SEEN"
	else bad=1; fi
	cp "$1" "$t/$1"
}
# message 4 or the answer to a group key is lost, and the access point asks again (lostAnswers in wpa3_cases.h); clear key messages (clearKeys)
CLEAR_RX='!anx_clear4_rx(&clear4, eth, 14 + payload, mac, cur.r.bssid) && (keysSet || keyDue)'
. test/mutants_clear4.sh
# (a group key that is in goes in again: in MediaTek's list, with its driver's own refusal out; here installKey() refuses the same key once more by itself)
# the pairwise key goes into the card once message 4 has got there (keyWaits in test_wpa3_qwx.cpp)
try $B 'the key goes in at once' '	return got || ms >= kFourthMs;' '	return true;'
try $B 'the key waits for an acknowledgement for ever' '	return got || ms >= kFourthMs;' '	return got;'
try $B 'the key always waits as long as it may' '	bool got = keyMsgSent && qwx_card_tx_watched(card) > 0;' '	bool got = false;'
try $B 'a lost message 4 counts as heard' 'qwx_card_tx_watched(card) > 0' 'qwx_card_tx_watched(card)'
try $B 'the report of message 2 counts for message 4' '			qwx_card_tx_watch(card);' '			if (!keyDue) qwx_card_tx_watch(card);'
try $B 'the wait does not start again with an answer' '		keyMsgAt = nowMs();' '		if (!keyDue || !keyMsgAt) keyMsgAt = nowMs();'
try $B 'anything in clear is taken while the key waits' 'mac, cur.r.bssid) && (keysSet || keyDue)' 'mac, cur.r.bssid) && keysSet'
try $R 'clear: message 3 for somebody else is taken' 'memcmp(eth, own, 6) || ' ''
try $B 'a forged message 3 ends the join' '		if (keyDue && (ev & (ANX_WPA_EV_BAD_MIC | ANX_WPA_EV_BAD_IE)))' '		if (false)'
try $B 'data is sent before there is a key' '(linkState != kLinkUp && !(eapol && linkState == kLinkKeying))' '(linkState != kLinkUp && linkState != kLinkKeying)'
try $B 'a silent access point is not asked again' '		again = !again && ones == 1;' '		again = false;'
try $B 'a silent access point is waited for to the end' 'nowMs() - heardAt >= kSilentMs' 'false'
try $B 'the end of the first try is told' ' && !(again && state != kLinkUp)' ''
try $B 'thrown out without message 4, and no second try' '			again = !again && wpa.done; ' '			again = false; '
try $B 'a waiting key outlives the join' '	keysSet = txQuiet = false;
	dropDue();' '	keysSet = txQuiet = false;'
try $B "a supplicant's key goes in at once" '	const bool waits = linkState == kLinkKeying && !keysSet && (k.pairwise || keyDue);' '	const bool waits = false;'
try $B "a supplicant's group key overtakes the pairwise one" '&& (k.pairwise || keyDue);' '&& k.pairwise;'
try $B "a supplicant's group key is forgotten" '			if (k[i].keyLen)' '			if (false)'
try $B "a supplicant's keys stay in memory" '		anxWipe(due, sizeof due);
		IOLockUnlock(evLock);
		for' '		IOLockUnlock(evLock);
		for'
try $Q 'another frame is taken for the one asked about' 'tx_data->nth != sc->sc_tx_watched || ' ''
try $Q 'the queue manager reports every frame as acknowledged' 'qwx_dp_tx_told(sc, tx_data, ts->status == HAL_WBM_TQM_REL_REASON_FRAME_ACKED);' 'qwx_dp_tx_told(sc, tx_data, 1);'
try $Q 'the firmware reports every frame as acknowledged' 'ts->msdu_id], ts->acked);' 'ts->msdu_id], 1);'
try $Q 'a frame number of the card is not looked at' '	if (ts->msdu_id < sc->hw_params.tx_ring_size)
		qwx_dp_tx_told' '	if (1)
		qwx_dp_tx_told'
try $Q 'what the card could not decrypt is handed on' 'WMI_RX_STATUS_ERR_DECRYPT |' '0 |'
try $Q 'what it had no key for is handed on' 'WMI_RX_STATUS_ERR_KEY_CACHE_MISS |' '0 |'
try $Q 'a wrong MIC is handed on' 'if (rx_ev.status & WMI_RX_STATUS_ERR_MIC) {' 'if (0) {'
try $Q 'the firmware is not told of the protection' 'cmd->peer_flags |= WMI_PEER_PMF;' ';'
try $B 'nothing sealed' 'if (pmf.on && pmf.keyed)
			pn = ++mgmtTxPn;' ''
try $B 'one packet number for all' 'pn = ++mgmtTxPn;' 'pn = 7;'
try $B 'no room for the MIC' 'len += ANX_CCMP_MORE;' 'len += ANX_CCMP_HDR;'
try $B 'not marked as protected' 'f[1] |= 0x40;
		len +=' 'len +='
try $B 'all is protected, ours or not' 'if (anx_pmf_is_robust(f, len)) {' 'if (true) {'
try $B 'forged farewells are believed' 'return v == ANX_PMF_PASS;' 'return v == ANX_PMF_PASS || v == ANX_PMF_ASK;'
try $B 'half in its name is passed on' 'v = anx_pmf_rx(&pmf, f, &n, sealed, nowMs(), trid, out);
		len = (uint32_t)n;
	}' 'v = anx_pmf_rx(&pmf, f, &n, sealed, nowMs(), trid, out);
		len = (uint32_t)n;
	} else if (!sealed) v = ANX_PMF_PASS;'
try $B 'only addr2 counts' '(!memcmp(f + 10, cur.r.bssid, 6) || !memcmp(f + 16, cur.r.bssid, 6)) && !believed' '!memcmp(f + 10, cur.r.bssid, 6) && !believed'
try $B 'only addr3 counts' '(!memcmp(f + 10, cur.r.bssid, 6) || !memcmp(f + 16, cur.r.bssid, 6)) && !believed' '!memcmp(f + 16, cur.r.bssid, 6) && !believed'
try $B 'whoever it is for' ' && (group || !memcmp(f + 4, mac, 6));' ';'
try $B 'disassociations are not looked at' '(sub == 0xc0 || sub == 0xa0 || sub == 0xd0) &&' '(sub == 0xc0 || sub == 0xd0) &&'
try $B 'actions are not looked at' '(sub == 0xc0 || sub == 0xa0 || sub == 0xd0) &&' '(sub == 0xc0 || sub == 0xa0) &&'
try $B 'a protected frame to all is taken' 'ok = !group && pmf.keyed &&' 'ok = pmf.keyed &&'
try $B 'a protected frame before there is a key' '!group && pmf.keyed && len' '!group && len'
try $B 'old packet numbers are taken' 'anx_ccmp_hdr_pn(f + 24) > mgmtRxPn' 'true'
try $B 'the last one is taken twice' 'anx_ccmp_hdr_pn(f + 24) > mgmtRxPn' 'anx_ccmp_hdr_pn(f + 24) >= mgmtRxPn'
try $B 'the number is not kept' 'mgmtRxPn = anx_ccmp_hdr_pn(f + 24);' ''
try $B 'a new key begins with the old numbers' '		mgmtRxPn = 0;
		IOLockUnlock' '		IOLockUnlock'
try $B 'any key number' ' && !(f[27] >> 6)' ''
try $B 'fragments are taken' ' && !(f[22] & 0x0f)' ''
try $B 'more fragments are taken' '!(f[1] & 0x84)' '!(f[1] & 0x80)'
try $B 'short frames are opened' 'len >= 24 + ANX_CCMP_MORE && ' ''
try $B 'its header stays in' 'f += ANX_CCMP_HDR;' ''
try $B 'the MIC stays in' 'len -= ANX_CCMP_MORE;' 'len -= ANX_CCMP_HDR;'
try $B 'its questions are not answered' '		sa.reply = true;' ''
try $B 'the access point is never asked' '		sa.ask = true;' ''
try $B 'nobody is told to answer' '		events |= EV_SA;
' ''
try $B 'asked once only' '			t = anx_pmf_poll(&pmf, nowMs(), ask);' '			;'
try $B 'asked as seldom as the tick comes' 'pmf.query || keyDue ? 50 : 1000' 'keyDue ? 50 : 1000'
try $B 'no answer is no loss' '	if (t == ANX_PMF_LOST) {' '	if (false) {'
try $B 'what was never sent counts' '			pmf.asked--; ' '			; '
try $B 'a scan counts against it' '		if (away)' '		if (false)'
try $B 'a scan ends with its question' '		if (!(got & EV_SA))' '		if (true)'
try $B 'nothing is answered during a scan' '		saWork(true);                   /*' '		;                   /*'
try $B 'the farewell goes with its key' 'for (int i = 0; pmf.on && i < 90; i++) {' 'for (int i = 0; false; i++) {'
try $B 'it is waited for for ever' 'pmf.on && i < 90;' 'pmf.on;'
try $B 'protection not begun' '	anx_pmf_start(&pmf, mac, cur.r.bssid, w3.protect);' ''
try $B 'protection though it was not agreed' 'anx_pmf_start(&pmf, mac, cur.r.bssid, w3.protect)' 'anx_pmf_start(&pmf, mac, cur.r.bssid, 1)'
try $B 'never keyed' '		anx_pmf_keyed(&pmf);' ''
try $B 'the management group key is not kept' 'int r = anx_pmf_set_igtk(&pmf, (unsigned)wpa.igtk_id, wpa.igtk_ipn, wpa.igtk, ANX_IGTK_LEN);' 'int r = 1;'
try $B 'protection stays on after the link' '		anx_pmf_start(&pmf, zeroMac, zeroMac, 0);' ''
try $B 'what was left to say stays' '		bzero(&sa, sizeof sa);' ''
try $B 'the card is not told of the protection' '	j.pmf = w3.protect;' ''
try $B 'the card is always told of a protection' '	j.pmf = w3.protect;' '	j.pmf = 1;'
try $B 'not on by itself' '	w3.allow(true);' ''
try $B 'announced though the switch is off' '(w3.saeCan ? kWiFiSecWPA3SAE : 0)' 'kWiFiSecWPA3SAE'
try $B 'protection announced always' '(w3.pmfCan ? kCapProtectedMgmt : 0)' 'kCapProtectedMgmt'
try $B 'protection never announced' '(w3.pmfCan ? kCapProtectedMgmt : 0)' '0'
try $B 'the key for all is not installed at the join' '	if (news & ANX_WPA_EV_INSTALL_IGTK)
		installIgtk();' ''
try $B 'nor at a new group key' '	if (ev & ANX_WPA_EV_INSTALL_IGTK)
		installIgtk();' ''
try $B 'macOS hears of each try' 'if (!w3.hold(state, reason) && !(' 'if (!('
try $B 'macOS hears of none' 'void say(int reason) { if (!b->joinWaits()) b->client->wifiLinkChanged(kLinkDown, reason); }' 'void say(int) {}'
try $B 'its scan entry is dropped between two tries' '					x.valid = true;' ''
try $B 'the frames of WPA3 are not waited for' 'if (sub == 0xb0 && w3.heard(f + 24, len - 24)) {' 'if (false) {'
try $B 'the join does not end with the driver (hangs)' 'return e & (EV_FW_ERROR | EV_QUIT) ? Wpa3Join::kEnd : ' 'return '
try $B 'the driver thread does not hear of its end' '					b->post(e & (EV_FW_ERROR | EV_QUIT));' '					;'
try $B 'sleep does not end the exchange' 'bool cancelled() { return b->joinCancelled(); }' 'bool cancelled() { return false; }'
try $B 'sleep does not end the handshake' '	while (!joinCancelled()) {              /* (sleep too' '	while (true) {              /* (sleep too'
try $B 'a farewell does not end the exchange' ' e & EV_DEAUTH ? Wpa3Join::kBye :' ''
try $B 'its comeback time is not kept' 'st == 30 && w3.protect && comebacks < 2' 'false'
try $B 'it may say so for ever' ' && comebacks < 2' ''
try $B 'it may say any time' '				if (later > 2000)
					later = 2000;' ''
try $B 'macOS is told WPA2' 'w3.security(openNet)' '(openNet ? kWiFiSecOpen : kWiFiSecWPA2PSK)'
try $J 'the password stays after a join that never began' '(an attempt may end before its exchange began) */
			anxWipe(&sae, sizeof sae);' '*/'
try $J 'its frames are still waited for after a join that never began' '			wanted = false;' ''
try $J 'the exchange stays in memory' '		anxWipe(&sae, sizeof sae);
		return r;' '		return r;'
try $J 'told twice' '(tried || held)' '(tried)'
try $J 'the protection is not looked for' 'if (r < 0) {' 'if (false) {'
try $J 'WPA3 without protected management frames' 'anx_pmf_negotiate(rsn, len, pmfCan, 1) < 0' 'false'
try $J 'WPA2 changes by itself' '!pmfWide && !anx_pmf_required(rsn, len)' 'false'
try $J 'its own supplicant joins a protected network' 'pmfCan && !(p.flags & kJoinExternalSupplicant)' 'pmfCan'
try $J 'WPA3 where it is not offered' '			if (!anx_sae_offered(rsn, len, &must)) {' '			if (false) {'
# what shows that the access point lives (../src/mlme/ap_life.h): ONLY=life:
try $B 'life: its data shows nothing' '		} else {
			apLife = nowMs();
		}' '		}'
try $B 'life: its protected management frames show nothing' '			mgmtRxPn = anx_ccmp_hdr_pn(f + 24);
			apLife = nowMs();' '			mgmtRxPn = anx_ccmp_hdr_pn(f + 24);'
try $B 'life: a replay or a frame under a group key counts' '			/* (under a group key, which everybody on the network has, or a replay; qwx_rxkey.h for the usual frames) */' '			apLife = nowMs();'
try $B 'life: data to everybody counts' '		if (!(f[4] & 1))
			anx_clear4_keyed(&clear4);' '		apLife = nowMs();
		if (!(f[4] & 1))
			anx_clear4_keyed(&clear4);'
try $B 'life: data in clear counts while the keys are agreed on' 'else if (openNet && !(f[4] & 1))' 'else if (!keysSet && !(f[4] & 1))'
try $B 'life: what is in clear counts' 'else if (openNet && !(f[4] & 1))' 'else if (!(f[4] & 1))'
try $B 'life: what passes as a message 3 in clear counts' '	if (eapol && externalSupplicant && early) {' '	if (!(flags & kRxiHwDecrypted) && (keysSet || keyDue)) apLife = nowMs();
	if (eapol && externalSupplicant && early) {'
try $B 'life: on an open network data shows nothing' 'else if (openNet && !(f[4] & 1))' 'else if (false)'
try $B 'life: on an open network data to everybody counts' 'else if (openNet && !(f[4] & 1))' 'else if (openNet)'
try $B 'life: that of the link before is kept' '	apAskAt = apLife = 0;' '	apAskAt = 0;'
try $B 'life: the next round is never set' '		apAskAt = apAskNext(life, now);' ''
echo "mutants_wpa3_qwx (${PART:-all}): $n in all, $([ $bad = 0 ] && echo ok || echo FAILED)"
exit $bad
