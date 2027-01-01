#!/bin/bash
# each rule of the driver taken out once; the made-up card must notice every time. After run.sh with the same O (its objects).
# ONLY=text runs those whose name has it. A mutant that only ends in a time-out is reported as such: then the test doesn't say why
LOW="nice -n 39"; command -v chrt >/dev/null && LOW="$LOW chrt -b 0"	# right in front of the program: whoever starts this may have a priority of its own
cd "$(dirname "$0")/../.." || exit 1
O=${O:?the directory run.sh used}; m=$O/mutant; mkdir -p "$m"; bad=0; n=0
F="-DRTW_HOST_MMIO -std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment,shift,shift-base,function -fno-strict-aliasing -fno-omit-frame-pointer -include src/ath9k/ath9k_names.h -Isrc/rtw89/include -Isrc/ath9k"
S=src/ath9k/ath9k_drv.c H=$F
try() {		# WHAT, the text, what it becomes. S: the file, H: its flags; an object of the same name is left out
	case $1 in *"$ONLY"*) ;; *) return ;; esac
	F=$2 T=$3 perl -0777 -pe '$f = $ENV{F}; $n = () = /\Q$f\E/g; die if $n != 1; s/\Q$f\E/$ENV{T}/' $S > "$m/$(basename $S)" 2>/dev/null || { echo "mutants: '$2' is not once in $S"; bad=1; return; }
	n=$((n + 1))
	local o; o=$(basename $S .c).o
	nice -n 39 clang $H -I"$(dirname $S)" -c "$m/$(basename $S)" -o "$m/new.o" &&
	nice -n 39 clang -fsanitize=address,undefined "$m/new.o" $(ls "$O"/card/{rtw89_lnx,os_host,unset,ath9k_drv,ath9k_rate,test_card}.o "$O"/card/wpa_*.o "$O"/hal/*.o | grep -v "/$o\$") -lpthread -o "$m/t" || { echo "does not build: $1"; bad=1; return; }
	CARDS=1 ASAN_OPTIONS=detect_leaks=0 timeout ${T:-200} $LOW "$m/t" > "$m/log" 2>&1; local rc=$?
	case $rc in
	0) echo "NOT caught: $1"; bad=1 ;;
	*) grep -q 'FAIL\|FAULT\|^card:\|Sanitizer\|runtime error' "$m/log" && echo "caught: $1: $(grep -m1 'FAIL\|FAULT\|^card:\|Sanitizer\|runtime error' "$m/log" | cut -c1-110)" || { echo "ended with $rc, without a word: $1"; bad=1; } ;;
	esac
}
try 'the session starts before older frames are out' 'i < 500 && A->up && under_way' 'false && under_way'
try 'a hole is never told to the access point' "t->bar = true;			/* the access point waits for this one until it is told not to */" ';'
try 'a frame goes only once' '++b->tries < TRIES' 'false'
try 'somebody else'"'"'s block ack counts' '(!r->ba || r->tid != b->tid)' 'false'
try 'every frame of an aggregate counts as received' '(!p.aggr || a9k_acked(r->seq, r->bitmap, b->sn))' 'true'
# (an aggregate over more than 64 numbers can't be had: the window has 60)
try 'frames before a lost report stay' 'for (; k; k--) {' 'for (; false; k--) {'
try 'a receive buffer without a report stops the ring' 'if (k >= last)' 'if (true)'
try 'only the next receive buffer is looked at' 'last = far ? g->in : min(g->in, 2)' 'last = min(g->in, 2)'
try 'a stuck queue is not noticed' 'if (!q->n || ms_since(q->p[q->head].since) < STUCK_MS)' 'if (true)'
try 'a slow link counts as a card that stands still' '		q->p[q->head].since = rtw_os_now_ns();' '		;'
try 'never given up' 'if (++A->futile > 4)' 'if (false)'
try 'a card given up goes on' 'if (!A->gone && a9k_hal_there(A->hal)) {' 'if (false) {'
# (a pulled card that is not noticed: 'never given up' in mutants_loss.sh)
try 'bus mastering stays on' '	if (A->mastered)
		rtw_os_bus_master(A->pdev->os, false);' ''
try 'frames stay in the driver when the card is gone' '		while (A->q[ac].n)
			ppdu_done((u8)ac, NULL);
		while ((b' '		while ((b'
try 'a damaged frame is handed on' 'r->bad_crc || r->bad_other' 'false'
try 'a frame under a wrong key is handed on' '(r->bad_mic && !sealed) || len < hl + 4' 'len < hl + 4'
try 'the filler stays in the frame' 'd += hl & 3;' ';'
try 'frames wait through a change of keys' 'if (pair && A->keys[slot].on)
		drop_all("key");' ''
try 'a frame the chip has no key for counts as opened' ' && r->key != 0xff)' ')'
try 'the group key is found by address' 'A->keys[slot].mac[0] |= 1;' ';'
try 'a session is asked for with frames still under way' 'if (under_way(p->tid & 15)) {' 'if (false) {'
try 'a used receive buffer never goes back to the card' 'while (g->in < g->depth) {' 'while (false) {'
try 'the header says a wrong key number' '0x20 | key->keyidx << 6' '0x20 | 1 << 6'
try 'a chip that reports faults without an end is set up for ever' 'if (++A->faults > 5)' 'if (false)'
try 'an 802.11n network gets none of the old rates' 'a9k_rates_old(&A->rates, (u16)legacy);' ''
try 'long frames keep their slow rates' '		a9k_rates_long(&A->rates, &c, b->air);
		if (b->noack)' '		if (b->noack)'
try 'aggregates although only the old rates arrive' '|| !a9k_rates_aggr(&A->rates)) {' ') {'
H="-O1 -g -std=gnu11 -w -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize=alignment,shift,shift-base,function -I src/ath9k/hal -I src/ath9k/hal/ar9300 -I src/ath9k"
S=src/ath9k/ath9k_hal_glue.c
try 'a card without calibration is taken' 'if (AH9300(h->ah)->calibration_data_source == calibration_data_none) {' 'if (false) {'
try 'a domain the list does not know refuses the card' 'CTRY_DEFAULT, WORLD_DOMAIN, AH_TRUE' 'CTRY_DEFAULT, SKU_NONE, AH_TRUE'
try 'the chip is not told to look for keys of frames to many' 'set_cap(h, HAL_CAP_MCAST_KEYSRCH, 1);' ''
try 'the chip is not told how much room a frame has' 'set_cap(h, HAL_CAP_RXBUFSIZE, bytes);' ''
S=src/ath9k/hal/ar9300/ar9300_recv_ds.c
try 'a frame the chip does not call good keeps its key' 'if ((rxs->rs_status & ~HAL_RXERR_KEYMISS) == 0) {' 'if (0) {'
try 'a frame that is not good for no reason keeps its key' 'if ((rxs->rs_status & ~HAL_RXERR_KEYMISS) == 0) {' 'if (rxs->rs_status == 0 && (rxsp->status11 & AR_phyerr)) {'
try 'a new signal behind it leaves the key' 'if ((rxs->rs_status & ~HAL_RXERR_KEYMISS) == 0) {' 'if (rxs->rs_status == 0 && !(rxsp->status11 & AR_phyerr)) {'
try 'a frame with a new signal behind it is lost' 'rxs->rs_keyix = HAL_RXKEYIX_INVALID;
        }
    } else {' 'rxs->rs_status |= HAL_RXERR_PHY;
        }
    } else {'
try 'a good frame gets no key' '    } else {
        if (rxsp->status11 & AR_position_bit) {' '    } else {
        rxs->rs_keyix = HAL_RXKEYIX_INVALID;
        if (rxsp->status11 & AR_position_bit) {'
S=src/ath9k/hal/ar9300/ar9300_attach.c
try 'a card that says it is part of a system on a chip is believed' 'case AR_SREV_VERSION_WASP:
        case AR_SREV_VERSION_SCORPION:' 'case AR_SREV_VERSION_SCORPION:'
S=src/ath9k/hal/ar9300/ar9300_eeprom.c
try 'an over-long calibration block is read' 'if (compression_header_length + osize + compression_checksum_length > (int) sizeof(word)) {' 'if (0) {'
S=src/ath9k/ath9k_rate.c
rate() {	# WHAT, the text, what it becomes: seen by test_rate.c alone
	case $1 in *"$ONLY"*) ;; *) return ;; esac
	F=$2 T=$3 perl -0777 -pe '$f = $ENV{F}; $n = () = /\Q$f\E/g; die if $n != 1; s/\Q$f\E/$ENV{T}/' $S > "$m/rate.c" 2>/dev/null || { echo "mutants: '$2' is not once in $S"; bad=1; return; }
	n=$((n + 1))
	nice -n 39 clang -O1 -w -Isrc/ath9k test/ath9k/test_rate.c "$m/rate.c" -lm -o "$m/rate" || { echo "doesn't compile: $1"; bad=1; return; }
	if timeout 100 "$m/rate" > "$m/log" 2>&1; then echo "NOT CAUGHT: $1"; bad=1; else echo "caught: $1: $(grep -m1 FAIL "$m/log")"; fi
}
[ -n "$ONLY" ] || rate 'nothing changed (must pass)' 'int from = t->best;' 'int from = t->best; ' | grep -q 'NOT CAUGHT' || { echo "mutants: the right rate code fails"; bad=1; }
rate 'a silent link leaves it at the slowest rate for ever' 'if (!from)' 'if (0)'
rate 'after silence it starts from the very top' 'from > 1 && t->r[from - 1].ht; from--' '0;'
rate 'it does not step down on a silent link' '(uint8_t)(from ? from - 1 : 0)' '(uint8_t)(from ? from : 0)'
rate 'long frames end at 1 Mbit/s every time' 'if (k && fits' 'if (0 && fits'
rate 'three tries of 12 ms each' '		c->tries[k] = 1;' ''
rate 'the last resort is gone where only it arrives' '|| !worth(t, at))' '|| 1)'
hal() {		# the seam to the hardware layer, seen by test_hal
	case $1 in *"$ONLY"*) ;; *) return ;; esac
	S=src/ath9k/ath9k_hal_glue.c
	F=$2 T=$3 perl -0777 -pe '$f = $ENV{F}; $n = () = /\Q$f\E/g; die if $n != 1; s/\Q$f\E/$ENV{T}/' $S > "$m/glue.c" 2>/dev/null || { echo "mutants: '$2' is not once in $S"; bad=1; return; }
	n=$((n + 1))
	nice -n 39 clang -O1 -g -std=gnu11 -w -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize=alignment,shift,shift-base,function -Isrc/ath9k/hal -Isrc/ath9k/hal/ar9300 -Isrc/ath9k \
		test/ath9k/test_hal.c "$m/glue.c" $(ls "$O"/hal/*.o | grep -v '/ath9k_hal_glue.o$') -o "$m/hal" || { echo "doesn't compile: $1"; bad=1; return; }
	if timeout 100 $LOW "$m/hal" > "$m/log" 2>&1; then echo "NOT CAUGHT: $1"; bad=1; else grep -q FAIL "$m/log" && echo "caught: $1: $(grep -m1 FAIL "$m/log")" || { echo "ended without a word: $1"; bad=1; }; fi
}
hal 'the noise reading is taken for dBm' 'return -95 + (over > 0 ? over : 0);' 'return c && c->rawNoiseFloor ? c->rawNoiseFloor : -96;'
hal 'noise above the nominal is left out' '(over > 0 ? over : 0)' '0'
hal 'a signal is read from the middle of an aggregate' '(rs.rs_isaggr && rs.rs_moreaggr)' '0'
hal 'a signal below zero counts' 'rs.rs_rssi < 0 ||' ''
[ $bad = 0 ] && echo "ath9k mutants: $n of $n caught"
exit $bad
