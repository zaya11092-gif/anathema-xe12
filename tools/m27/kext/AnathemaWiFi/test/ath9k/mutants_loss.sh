#!/bin/bash
# the rules about a card that lost its registers or that is silent for a while, taken out once each (loss_card.h or a part of silence.h alone). After run.sh with the same O, and not beside mutants.sh. JOBS=n at a time (3)
cd "$(dirname "$0")/../.." || exit 1
O=${O:?the directory run.sh used}; M=$O/mutant-loss; mkdir -p "$M"; n=0; : > "$M/result"
F="-DRTW_HOST_MMIO -std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment,shift,shift-base,function -fno-strict-aliasing -fno-omit-frame-pointer -include src/ath9k/ath9k_names.h -Isrc/rtw89/include -Isrc/ath9k"
P='FAIL\|FAULT\|^card:\|Sanitizer\|runtime error'
G="-std=gnu11 -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment,shift,shift-base,function -fno-strict-aliasing -Isrc/ath9k/hal -Isrc/ath9k/hal/ar9300 -Isrc/ath9k"
one() {		# NUMBER WHAT TEXT BECOMES [TESTS] [CARD] [TEXT BECOMES in ath9k_hal_glue.c]
	local m=$M/$1 seen glue=$O/hal/ath9k_hal_glue.o; mkdir -p "$m"
	if [ -n "$7" ]; then
		F=$7 T=$8 perl -0777 -pe '$f = $ENV{F}; $n = () = /\Q$f\E/g; die if $n != 1; s/\Q$f\E/$ENV{T}/' src/ath9k/ath9k_hal_glue.c > "$m/ath9k_hal_glue.c" 2>/dev/null || { echo "BAD: '$7' is not once in ath9k_hal_glue.c" >> "$M/result"; return; }
		glue=$m/glue.o; nice -n 39 clang $G -c "$m/ath9k_hal_glue.c" -o "$glue" || { echo "BAD: does not build: $2" >> "$M/result"; return; }
	fi
	F=$3 T=$4 perl -0777 -pe '$f = $ENV{F}; $n = () = /\Q$f\E/g; die if $n != 1; s/\Q$f\E/$ENV{T}/' src/ath9k/ath9k_drv.c > "$m/ath9k_drv.c" 2>/dev/null || { echo "BAD: '$3' is not once in ath9k_drv.c" >> "$M/result"; return; }
	nice -n 39 clang $F -c "$m/ath9k_drv.c" -o "$m/new.o" &&
	nice -n 39 clang -fsanitize=address,undefined "$m/new.o" $(ls "$O"/card/{rtw89_lnx,os_host,unset,ath9k_rate,test_card}.o "$O"/card/wpa_*.o "$O"/hal/*.o | grep -v ath9k_hal_glue) "$glue" -lpthread -o "$m/t" || { echo "BAD: does not build: $2" >> "$M/result"; return; }
	# (SILENT=2 is silent at random: one run finds a fault there in about 14 of 16 cases)
	for _ in $([ "$5" = SILENT=2 ] && echo 1 2 3 || echo 1); do
		seen=$(env "${5:-LOSS=1}" CARD=${6:-0} CARDS=$((${6:-0} + 1)) ASAN_OPTIONS=detect_leaks=0 timeout "${T:-600}" stdbuf -oL nice -n 39 "$m/t" 2>&1 | tee "$m/log" | grep -a -m1 "$P" | cut -c1-120)
		[ -z "$seen" ] || break
	done
	if [ -n "$seen" ]; then echo "caught: $2: $seen"; elif grep -aq ', 0 failed' "$m/log"; then echo "NOT caught: $2"; else echo "BAD: no word, no end: $2"; fi >> "$M/result"
}
try() {
	while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-3}" ]; do sleep 1; done
	n=$((n + 1)); one $n "$@" &
}
try 'nothing changed (must not be caught)' 'static bool kept(void)' 'static bool  kept(void)'
try 'no look before a frame goes to the card' '	if (!A->lost && !kept())
		silent();
	if (!A->lost)
' '	if (!A->lost)
'
try 'the frame goes to the card all the same' '	if (!A->lost)
		a9k_hal_tx_put' '	a9k_hal_tx_put'
try 'the tick does not look' 'if (A->lost || !kept())' 'if (A->lost)'
try 'the tick is not told' '	if (!A->lost)
		mod_delayed_work(NULL, &A->tick, 0);' ''
try 'only the address is looked at, not the key' 'bool key = A->keys[PAIR_SLOT].on;' 'bool key = false;'
try 'losses without an end' 'return faulty("the card lost its registers");' '{ restart("the card lost its registers"); return; }'
try 'the keys are not put back' '	hw_keys(was);' ''
try 'frames from the ring under the new channel' '	if (A->up && answers())
		quiet(true);				/* what is still in the ring was heard on the old one */
	A->now.freq = freq;' '	A->tuned = A->now.freq = freq; if (A->up && answers()) quiet(true);'
try 'a card that never shows the key gets frames all the same' 'bool key = A->keys[PAIR_SLOT].on;' 'bool key = false;' MORE=2
try 'a card that never shows the key is set up anew without an end' 'return faulty("the card lost its registers");' '{ restart("the card lost its registers"); return; }' MORE=2
try 'given up at the first silence' 'if (cardSilent(&A->silent_ms, !there, rtw_os_now_ns() / 1000000))' 'if (!there)' SILENT=S
try 'never given up' 'if (cardSilent(&A->silent_ms, !there, rtw_os_now_ns() / 1000000))' 'if (false)' SILENT=3
try 'a silence between two reads is not noticed' '			if (!a9k_hal_there(A->hal) || readl((u8 *)rtw_os_bar(os) + off) != ~0u)
				silent();' '' SILENT=2
# (the looks inside a silence cover for each other: all out at once. The one at the end of a reset is covered by the one before every frame)
try 'a silence that ends with the look itself is not noticed' '		if (A->asking) {
			silent();
		} else {
			A->asking = true;
			if (!a9k_hal_there(A->hal) || readl((u8 *)rtw_os_bar(os) + off) != ~0u)' '		if (!A->asking) {
			A->asking = true;
			if (!a9k_hal_there(A->hal))' SILENT=2 1 ' && mac != ~0u' ''
try 'a reset that fell silent gives the card up' 'if (go(false) && !A->lost)
		gone(why);' 'if (go(false))
		gone(why);' SILENT=2
try 'memory used again before the reset' 'A->up && A->lost ? &A->later : &A->free' '&A->free' SILENT=5
try 'nothing handed back when given up' '		all_back();				/* a stop' '		/* a stop' SILENT=3
wait
cat "$M/result"
c=$(grep -c '^caught' "$M/result")
[ "$c" = $((n - 1)) ] && [ "$(grep -c '^NOT caught: nothing changed' "$M/result")" = 1 ] && echo "ath9k losses: $c of $((n - 1)) caught" && exit 0
exit 1
