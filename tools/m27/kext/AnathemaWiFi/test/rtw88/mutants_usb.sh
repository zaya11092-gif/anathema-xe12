#!/bin/bash
# mutants_usb.sh: the rules of the USB transport taken out one at a time; test_usb must notice every time. After run.sh with the same O (its
# objects), F and RTW88_FW. A line that is not in the source any more is NOT RUN, which is a failure of this list. WHY=1: say by what each was noticed
# (STEPS: only usb.c is counted here; the unchanged driver takes 335 thousand)
cd "$(dirname "$0")/../.." || exit 1
. test/judge.sh
r=$(mktemp -d); trap 'rm -rf "$r"' EXIT; n=0
Z="-include src/rtw88/rtw88_80211.h -Isrc/rtw88/include -Isrc/rtw89/include"
one() {         # DIRECTORY, PART of test_usb, FILE, WHAT, the text, what it becomes
	local d=$1 part=$2 c=$3 o; o=$(basename "$3" .c)
	mkdir -p "$d/o"; cp -r src test "$d/"; cp -p "$O"/*.o "$d/o/"; rm "$d/o/test_card.o"; cp -p "$O/odd/test_usb.o" "$d/o/"
	F=$5 T=$6 perl -0pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t if $i >= 0' "$c" > "$d/$c"
	! cmp -s "$c" "$d/$c" || { echo "NOT RUN, the line is not in $c: $4"; return 1; }
	hang "$4" "$d" || return 1
	(cd "$d" && nice -n 39 clang $F $Z $H -w -c "$c" -o "o/$o.o" && nice -n 39 clang -fsanitize=address,undefined o/*.o $HO -lpthread -Wl,--wrap=ieee80211_stop_queue -o m) || { echo "NOT RUN, does not build: $4"; return 1; }
	STEPS=100000000 ONLY=$part CHIP=8822b ASAN_OPTIONS=detect_leaks=0 judge "$4" "$d/log" 200 "$d/m" || return 1
	[ -z "${WHY:-}" ] || echo "$4: $SEEN"
}
try() {
	n=$((n + 1)); while [ "$(jobs -rp | wc -l)" -ge "${J:-4}" ]; do sleep 0.2; done
	{ one "$r/$n" "$@" && touch "$r/$n.ok"; rm -rf "${r:?}/$n"; } &
}
U=src/rtw88/linux/usb.c B=src/rtw88/linux/rtw8822b.c
try traffic $U 'frames in one transfer do not begin at 8 bytes' 'u32 next = ALIGN(skb->len, 8) - skb->len;' 'u32 next = 0;'
try traffic $U 'the sum over a joined transfer is left out' 'if (agg_num > 1)' 'if (false)'
try traffic $U 'only the first frame of a transfer is read' 'rtwusb->rx_pos + pkt_desc_sz < rtwusb->rx_len)' 'false)'
try traffic $U 'the next frame is looked for at the wrong place' 'rtwusb->rx_pos += round_up(skb_len, 8);' 'rtwusb->rx_pos += skb_len;'
try traffic $U 'the places for receiving are read out of order' '(slot + 1) % RTW_USB_SLOTS_IN' 'slot'
try stalls $U 'a stopped endpoint is never cleared' 'ret = rtw_os_usb_clear(rtwusb->os, pipe);
	if (ret) {' 'ret = 0;
	if (ret) {'
try stalls $U 'after clearing nothing is received' 'if (pipe == RTW_USB_IN && rtwusb->rx_on)
		rtw_usb_post_rx(rtwusb);' ''
try stalls $U 'one that stops again and again is not given up' 't->since > RTW_USB_STUCK_MS)
			return true;' 't->since > ~0ul / 2)
			return true;'
try silence $U 'a lost request is not asked again' '++rtwusb->failed >= RTW_USB_TRIES' 'true'
try silence $U 'a silent stick is asked for ever (hangs)' '++rtwusb->failed >= RTW_USB_TRIES' 'false'
try silence $U 'a stick once silent stays given up' 'rtwusb->dead = false;' ''
try frames_stay $U 'frames that stay in the stick are not noticed' 'jiffies - rtwusb->tx_slot[pipe - 1][i].since > RTW_USB_STUCK_MS' 'false'
try odd_bytes $U 'a length beyond what came is believed' 'if (skb_len > left) {' 'if (false) {'
try pulled $U 'a stick that is gone is asked again' 'if (ret == -ENODEV) {
			rtwusb->dead = true;' 'if (false) {'
try to_usb3 $U 'the stick is never sent to USB 3' 'if (!rtwdev->efuse.usb_mode_switch) {' 'if (true) {'
try to_usb3 $U 'at a port with USB 2 only it is sent again and again' 'if (u32_get_bits(pad_ctrl2, BIT_MASK_USB23_SW_MODE_V1) == BIT_USB_MODE_U3)' 'if (false)'
try to_usb3 $U 'a stick at USB 3 is sent there once more' 'if (cur_speed == USB_SPEED_SUPER)
		return 0;' ''
try levels $B 'the signal at 1 to 11 Mbit/s is off' 'pkt_stat->rx_power[RF_PATH_A] = pwdb - 110;' 'pkt_stat->rx_power[RF_PATH_A] = pwdb - 100;'
try levels $B 'only the first antenna counts' 'pkt_stat->signal_power = max3(pkt_stat->rx_power[RF_PATH_A],
				      pkt_stat->rx_power[RF_PATH_B],' 'pkt_stat->signal_power = max3(pkt_stat->rx_power[RF_PATH_A],
				      pkt_stat->rx_power[RF_PATH_A],'
wait; ok=$(ls "$r" | grep -c 'ok$')
echo "rtw88 usb mutants: $ok of $n caught"; [ "$ok" = "$n" ]
