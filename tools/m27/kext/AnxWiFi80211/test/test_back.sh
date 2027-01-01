#!/bin/bash
# Back to the stronger access point: the controller's own scan, join and link code, taken out of the source, between a made-up card
# and a made-up macOS that joins the strongest after a loss. test_back.sh FOLDER [COMPILER FLAGS]; SRC=FILE another AnxWiFiController.cpp;
# test_back.sh FOLDER mutants: with each part of the rule taken out, which it must notice. SPDX-License-Identifier: BSD-3-Clause
set -e; cd "$(dirname "$0")"; t=$1; shift; S=${SRC:-../src/AnxWiFiController.cpp} H=${HDR:-../include/anx_back_to_strong.h}
body() { awk -v f="AnxWiFiController::$1(" 'index($0, f) && !/^\t/ {on=1} on {print} on && /^}/ {n++; exit} END {exit !n}' "$S"; }
build() {
	{ body stopScan; body onScanDone; body backLook; body backMove; body onMoveAsked; body moveLook; body moveDecide; body moveTick; body moveEnds; body postJoinFailure; body setAside; body onLink; body lqmStart; body lqmTick
	  body reqScan; body reqScanAbort; body joinBegins; body reqAssociate; body reqLeave
	  body setStationMac; body giveStationMac; } > "$t/back.inc"
	awk '/^void AnxWiFiController::onScanResult\(/ {f=1} f && /^	const bool silent/ {on=1} on && /^	if \(!scanActive|^	if \(scanActive|post\(/ {exit} on {print; n++} /^}/ {if (f) exit} END {exit n < 5}' "$S" > "$t/heard.inc"
	cp "$H" "$t/anx_back_to_strong.h"
	sed -n "s/.*case kEvqFatal: \(.*\) ALOG(.*/#define FATAL \1 onLink(kLinkDown, e)/p" "$S" > "$t/fatal.inc"
	sed -n "s/.*case kEvqMove: *\(.*\)break;.*/#define MOVE \1/p" "$S" > "$t/move.inc"
	echo "#define MOVE_ON_LOOP $(grep -c 'addSource(wq, moveTimer)' "$S")" >> "$t/move.inc"
	${CXX:-clang++} -std=gnu++17 -Wall -Wno-unused -Werror "$@" -I"$t" -I../include -I../../AnathemaWiFi/include test_back.cpp -o "$t/test_back"
}
if [ "$1" = mutants ]; then
	. ../../AnathemaWiFi/test/judge.sh; NOTICED="$NOTICED|^back: .*: line "
	n=0 bad=0 s0=$S h0=$H; F="-g -fsanitize=address,undefined"; mkdir -p "$t/m"; t=$t/m
	build $F; "$t/test_back" || { echo "fails without a mutant"; exit 1; }
	while IFS='|' read -r what file edit; do
		[[ $what =~ ${ONLY:-.} ]] || continue
		n=$((n + 1)) S=$s0 H=$h0; [ $file = H ] && f=$h0 || f=$s0
		perl -0pe "$edit" "$f" > "$t/mut"; cmp -s "$f" "$t/mut" && { echo "changes nothing: $what"; bad=1; continue; }
		[ $file = H ] && H=$t/mut || S=$t/mut
		build $F > "$t/out" 2>&1 || { echo "does not build: $what"; bad=1; continue; }
		if judge "$what" "$t/out" 120 "$t/test_back"; then echo "caught: $what: $SEEN"; else bad=1; fi
	done <<'M'
the threshold is 5 dB higher|H|s/kWeak = -75/kWeak = -70/
the threshold is 5 dB lower|H|s/kWeak = -75/kWeak = -82/
asked to, it goes to an access point that does not finish the handshake|S|s/silent \|\| back.leftAlone/back.leftAlone/
7 dB are enough|H|s/kBetter = 12/kBetter = 7/
one look is enough|H|s/\+\+hits < 2/++hits < 1/
no pause|H|s/notBeforeMs = now \+ pause;//
both looks in one tick's time|H|s/kAgainMs = 4000/kAgainMs = 100/
the way to the new one is not shown|H|s/moved = awaiting = helping = true/moved = awaiting = true/
its channel is not added|S|s/\tback.lead\(&q, uptimeMs\(\)\);\n//
the pause never grows|H|s/pause = 2 \* pause > kPauseMaxMs[^;]*;//
the pause never shrinks again|H|s/now - movedMs >= kCalmMs/false/
one weak reading is enough|H|s/avg = \(\(readings[^;]*;/avg = 16 * rssi;/
the first reading weighs as much as all before|H|s/\(\(readings - 1\) \* avg \+ 16 \* rssi\) \/ readings/(avg ? 3 * avg + 16 * rssi : 64 * rssi) \/ 4/
other protection counts|H|s/if \(open \? [^\n]*\n\t\t\treturn;/(void)0;/
WPA3 is not known|S|s/back.wpa3 = wpa3;//
WPA2 after WPA3 failed is taken for WPA3|S|s/ && link.security != kWiFiSecWPA2PSK//
other names count|H|s/ \|\| memcmp\(r.ssid, name, nameLen\)//
a refusing one is tried again and again|H|s/else if \(memcmp\(bssid, target, 6\)\)\n\t\t\t\tleaveAlone\(target, now\);//
a network macOS does not come back to is left again|H|s/strayUntilMs = now \+ kLeftAloneMaxMs/strayUntilMs = 0/
sleep counts as not coming back|S|s/case kEvqFatal: looking = false; back.left\(\);/case kEvqFatal: looking = false;/;s/(void AnxWiFiController::stopScan\(\)\n\{\n)/$1/;s/if \(phase == kConnected\)\n\t\tback.left\(\);//
always every channel|H|s/all = !lookedAll \|\| now - allMs >= allWait/all = true/
never every channel again|H|s/all = !lookedAll \|\| now - allMs >= allWait/all = !lookedAll/
looks never get rarer|H|s/lookWait = 2 \* lookWait[^;]*;//
the switch does nothing|H|s/off \|\| !linked/!linked/;s/linked && !off/linked/
macOS hears the real reason|S|s/\t\tif \(moving && phase == kConnected\)\n\t\t\treason = 4;[^\n]*\n//
the loss is told before the card has left|S|s/\tbe->disconnect\(3\);\n\}\n/\tbe->disconnect(3); onLink(kLinkDown, 4);\n}\n/
a card that never says it left|S|s/if \(moving && uptimeMs\(\) - movingMs > 8000\)/if (false)/
only the average counts, not the last reading|H|s/ && last <= kWeak//
a scan of macOS is refused during a look|S|s/scanWaits = r == kWiFiErrBusy && looking/scanWaits = false/
a waiting scan never starts|S|s/if \(scanActive && scanWaits\) \{\n\t\t\tscanWaits = false;/if (false) {/
a waiting scan waits for ever for a lost look|S|s/\t\tif \(scanActive && scanWaits\)\n\t\t\tstopScan\(\);\n//
a lost look blocks all others|S|s/if \(iface && looking && uptimeMs\(\)/if (false && uptimeMs()/
a join gives up at a look not yet begun|S|s/i < 20 && r == kWiFiErrBusy/i < 0 \&\& r == kWiFiErrBusy/
a loss leaves the look running|S|s/\t\tif \(looking\)\n\t\t\tbe->abortScan\(\);[^\n]*\n//
a new address leaves the old link up|S|s/\t\t\tbe->disconnect\(3\);\n\t\t\}\n\t\treturn kIOReturnSuccess;/\t\t}\n\t\treturn kIOReturnSuccess;/
a join does not wait for the address|S|s/if \(int e = giveStationMac\(\)\)/if (int e = 0)/;s/if \(phase == kIdle\)\n\t\tstationMac.give\(be\);//
a leave of macOS is not told|S|s/\tsay\(trace.ends\(abort[^\n]*\n//
a lost link is not told|S|s/\t\tsay\(trace.ends\("the card"[^\n]*\n//
the strength is that of the join|S|s/\ttrace.rssi = rssi;\n//
the scans of macOS never count|S|s/if \(back.ended\(false, uptimeMs\(\)\)\)/if (false)/
an open network is promised to be left|S|s/p.security != kWiFiSecOpen && !back.off/!back.off/
the switch doesn't stop the promise|S|s/p.security != kWiFiSecOpen && !back.off/p.security != kWiFiSecOpen/
nothing is promised|S|s/\t\tp.flags \|= kJoinMoves;/\t\t(void)0;/
an open network is left when asked|S|s/back.mayMove\(uptimeMs\(\)\), !joinSecured/back.mayMove(uptimeMs()), false/
a refusal is not sent|S|s/if \(v == AnxBtm::kRefuse\) \{\n\t\tbe->sendAction[^\n]*\n/if (v == AnxBtm::kRefuse) {\n/
no answer to a look|S|s/\tbtmLooking = false;\n\tbe->sendAction[^\n]*\n/\tbtmLooking = false;\n/
what our look hears is not judged|S|s/\t\tbtm.heard\([^\n]*\n/\t\t;\n/
another name is judged|S|s/looking && back.sameName\(r\)/looking/
the old one is shown to macOS as strong as it is|S|s/back.shown\(r.bssid, r.rssi, uptimeMs\(\)\)/r.rssi/
the scan of all channels is not kept short|H|s/fading = brief = asked/fading = asked/
every scan of all channels is kept short|H|s/\tbrief = false;\n//
the short scan lacks the old one's channel|H|s/if \(c != targetChannel && channels\[/if (0 \&\& channels[/
our own channel is not known|S|s/true, uptimeMs\(\), curChannel\)/true, uptimeMs())/
our own moves keep it short too|H|s/fading = brief = asked/fading = asked, brief = true/
the old one is left out instead of shown faint|S|s/(\tif \(!scanActive \|\| !iface\))/\tif (told.rssi != r.rssi)\n\t\treturn;\n$1/
asked moves have no limit|H|s/return !off && linked && now >= notBeforeMs && now >= strayMs/return !off \&\& linked/
the end of the look does not count|S|s/if \(btm.waiting && btmLooking\)/if (false)/
the time that is left is not kept|S|s/btm.waiting && uptimeMs\(\) < btm.untilMs/btm.waiting \&\& !btmLooking/;s/btmLooking \|\| left < 200 \? left : 200/200/;s/else if \(btm.waiting && btmLooking && !btmCut\)/else if (false)/;s/else if \(btm.waiting\) \{\n\t\tmoveDecide/else if (false) {\n\t\tmoveDecide/
a busy card is not asked again|S|s/\} else if \(btm.waiting && uptimeMs\(\) < btm.untilMs\) \{\n\t\tmoveLook\(\);/} else if (btm.waiting \&\& uptimeMs() < btm.untilMs) {\n/
a look is never called off|S|s/\t+moveEnds\(\);\n//g
the answer goes out after the move|S|s/btmGoing = true;\n\t\tmoveTimer->setTimeoutMS\(50\);/btmGoing = true;/
a request to move is thrown away|S|s/case kEvqMove: onMoveAsked\([^\n]*?\); break;/case kEvqMove: break;/
the event does not say that the request was protected|S|s/onMoveAsked\(s->data, s->len, s->a != 0\)/onMoveAsked(s->data, s->len, false)/
the rules do not hear that the request was protected|S|s/back\.wpa3, sealed, b \?/back.wpa3, false, b ?/
the rules do not hear that the link is WPA3|S|s/!joinSecured, back\.wpa3, sealed/!joinSecured, false, sealed/
a request before the link is up counts|S|s/if \(phase != kConnected \|\| moving \|\| btmGoing/if (moving || btmGoing/
gone before the answer is out|S|s/moveTimer->setTimeoutMS\(50\)/moveTimer->setTimeoutMS(0)/
a refusal after the yes|S|s/moving \|\| btmGoing \|\| going/moving || going/
the timer of a move is not on the work loop|S|s/\t\tok = addSource\(wq, moveTimer\) && ok;\n//
a line for every refusal|S|s/if \(v == AnxBtm::kLook \|\| !btmSaidMs[^\n]*\{/{/
M
	[ $bad = 0 ] && echo "back: $n of $n mutants caught"; exit $bad
fi
build "$@"; "$t/test_back"
