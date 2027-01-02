#!/bin/bash
# 802.11v, asked to move: anx_btm.h. test_btm.sh FOLDER, or test_btm.sh FOLDER mutants: with each part taken out, which it must notice.
# SPDX-License-Identifier: BSD-3-Clause
set -e; cd "$(dirname "$0")"; t=$1; H=../include/anx_btm.h W=../../AnathemaWiFi
build() { mkdir -p "$t/i"; cp "$1" "$t/i/anx_btm.h"; nice -n 39 ${CXX:-clang++} -std=gnu++17 -Wall -Werror -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -I"$t/i" -I$W/include -I$W/src/wpa test_btm.cpp -o "$t/test_btm"; }
build $H; "$t/test_btm"; [ "$2" = mutants ] || exit 0
. $W/test/judge.sh; NOTICED="$NOTICED|^btm: line "
n=0 bad=0
while IFS='|' read -r what edit; do
	[[ $what =~ ${ONLY:-.} ]] || continue
	n=$((n + 1)); perl -0pe "$edit" $H > "$t/mut"; cmp -s $H "$t/mut" && { echo "changes nothing: $what"; bad=1; continue; }
	build "$t/mut" > "$t/out" 2>&1 || { echo "does not build: $what"; bad=1; continue; }
	if judge "$what" "$t/out" 120 "$t/test_btm"; then echo "caught: $what: $SEEN"; else bad=1; fi
done <<'M'
another action counts|s/ \|\| body\[1\] != kRequest//
another category counts|s/body\[0\] != kWnm \|\| //
a request without a token is read|s/len < 3/len < 2/
open networks are followed|s/l.open \|\| //
a broken request is followed|s/ \|\| !read\(body \+ 3, len - 3, &left\)/ || (read(body + 3, len - 3, \&left), false)/
the limit on moves is not asked|s/!l.mayMove \|\| //
no pause between looks|s/looked && now - lookedMs < \([^;]*?lookWait\)/false/
looks that find nobody stay as frequent|s/\t\t\tlookWait = 2 \* lookWait[^\n]*\n//
and get rarer without end|s/2 \* lookWait > kLookRareMs \? \(uint32_t\)kLookRareMs : //
protected requests wait as well|s/l.sealed \? \(uint32_t\)kLookMs : lookWait/lookWait/
a good look does not end the long pause|s/\t\tlookWait = kLookMs;\n//
another link does not end the long pause|s/n = 0; lookWait = kLookMs;/n = 0;/
a request anybody can forge leads to a poor one|s/if \(!link.sealed && r.rssi < kPoor/if (false \&\& r.rssi < kPoor/
a poor one is refused though ours is no better|s/ && r.rssi < link.rssi\)\n\t\t\treturn;\n\t\tif/)\n\t\t\treturn;\n\t\tif/
a flood is answered|s/refused && now - refusedMs < kRefuseMs/false/
a repeat is answered|s/if \(body\[2\] == token\)/if (false)/
a second one in a look is not answered|s/if \(body\[2\] == token\)/if (true)/
nobody wanted is looked for|s/if \(onlyList && !anybody\(\)\)/if (false)/
the time is not looked at|s/if \(imminent && left && left/if (false \&\& left/
the time counts without a threat|s/if \(imminent && left &&/if (left \&\&/
gone only when thrown out|s/left - kAheadMs :/left :/
all channels in a hurry|s/ && !imminent;/;/
other channels for a full list|s/on = !onlyList && /on = /
unwanted ones are listened for|s/list\[i\].preference && list\[i\].channel == c/list[i].channel == c/
our own is a target|s/link.rssi = r.rssi;\n\t\t\treturn;/link.rssi = r.rssi;/
our own is not measured again|s/\t\t\tlink.rssi = r.rssi;\n//
one macOS avoids is taken|s/shunned \|\| //
any protection will do|s/ \|\| !asSafe\(r, ies, iesLen\)//
a weaker one beside it will do|s/weaker & ~link.security/weaker \& 0/
WPA2 beside WPA3 will do|s/ \| \(link.wpa3 \? kWiFiSecWPA2PSK : 0\)//
management frames may lose their protection|s/return !link.sealed \|\| offersPmf\(ies, iesLen\)/return true/
the capabilities are read past the end|s/l >= o \+ 2 && //
a cipher count is read past the end|s/if \(l < o \+ 2\)\n\t\t\t\t\treturn false;//
unwanted ones are taken|s/if \(!list\[i\].preference\)\n\t\t\t\t\treturn -1;//
those not in a full list are taken|s/!w && onlyList \? -1 : w/w/
a faint one is taken|s/ \|\| r.rssi < kFaint//
a worse one is taken|s/if \(!imminent && \(w/if (false \&\& (w/
the list's order does not count|s/1000 \+ w/1000/
the signal does not count|s/ \|\| \(rank == bestRank && r.rssi <= best\)//
no target in the answer|s/\t\tmemcpy\(reply \+ 5, bestBssid, 6\);\n//
yes without a target|s/bestRank \? kAccept : kNoCandidate/kAccept/
6 GHz counts|s/\(e\[10\] >= 131 && e\[10\] <= 137\) \|\| //
a group address counts|s/\(c.bssid\[0\] & 1\) \|\| //
channel 0 counts|s/!c.channel \|\| //
our own access point is listed|s/ \|\| !memcmp\(c.bssid, own, 6\)//
the list runs over|s/if \(n < kMost\)/if (true)/
a list too long forgets who is unwanted|s/\t\telse\n\t\t\tonlyList = true;[^\n]*\n//
a short entry is read|s/if \(l < 13\)\n\t\t\treturn false;//
a cut entry is read|s/len < 2 \|\| len - 2 < p\[1\]/len < 2/
the web address is not skipped|s/if \(mode & kUrl\)/if (false)/
the web address is not checked|s/ \|\| len - 1 < p\[0\]//
the end of the network is not skipped|s/if \(mode & kTermination\)/if (false)/
the end of the network is not checked|s/if \(len < 12\)\n\t\t\t\treturn false;//
a subelement runs over|s/l - o < 2 \|\| l - o - 2 < e\[o \+ 1\]/l - o < 2/
a preference of another length|s/if \(e\[o \+ 1\] != 1\)\n\t\t\t\t\treturn false;//
the list bit is not looked at|s/p\[0\] == 52 && \(mode & kList\)/p[0] == 52/
M
[ $bad = 0 ] && echo "btm: $n of $n mutants caught"; exit $bad
