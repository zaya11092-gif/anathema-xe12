# later.sh, sourced by run.sh after red.sh: the lists of planted faults take most of the time and share no file they write, so they are
# gathered and run at the end, one per processor.	later MAKER COMMAND...	MAKER: iwl, mt76, qwx or all.
# LISTS_PART=2/3: every third list from the second on, the rest on other computers.	LISTS_AT_ONCE=n: that many. MAKERS="iwl qwx": only those makers' lists and those of all; every other list is named as NOT RUN
LATER=() NOT_RUN=()
later() {
	local m=$1; shift
	local c; c=$(printf '%q ' "$@")
	case " ${MAKERS:-iwl mt76 qwx} all " in
	*" $m "*) LATER+=("$c") ;;
	*) NOT_RUN+=("$(tr ' ' '\n' <<< "$*" | grep '\.sh$') ($m)") ;;
	esac
}
run_one() {	# NUMBER COMMAND
	local s=$SECONDS rc what; what=$(eval "set -- $2"; for w; do case $w in *=*.o*|env|bash|INC=*|NOINC=*) ;; *) printf '%s ' "$w" ;; esac; done)
	eval "$2" > "$t/later.$1" 2>&1; rc=$?
	echo $rc > "$t/later.$1.rc"; echo "$what" > "$t/later.$1.what"
	until mkdir "$t/later.lock" 2> /dev/null; do sleep 1; done
	echo "== $what: rc $rc, $((SECONDS - s)) s"; cat "$t/later.$1"
	rmdir "$t/later.lock"
}
run_later() {
	local n=0 c k at=${LISTS_AT_ONCE:-$(nproc 2> /dev/null || getconf _NPROCESSORS_ONLN)}
	if [ -n "${LISTS_PART:-}" ]; then
		local all=("${LATER[@]}") i of=${LISTS_PART#*/}; LATER=()
		for i in "${!all[@]}"; do [ $((i % of + 1)) != "${LISTS_PART%/*}" ] || LATER+=("${all[i]}"); done
		echo "LISTS_PART=$LISTS_PART: ${#LATER[@]} of ${#all[@]} lists"
	fi
	for c in "${LATER[@]}"; do
		while [ "$(jobs -rp | wc -l)" -ge "$at" ]; do wait -n || :; done
		n=$((n + 1)); run_one $n "$c" &
	done
	wait
	for ((k = 1; k <= n; k++)); do		# a list that left no result was killed: red as well
		[ "$(cat "$t/later.$k.rc" 2> /dev/null)" = 0 ] || RED+=("list: $(cat "$t/later.$k.what" 2> /dev/null || echo "number $k, no result")")
	done
	[ ${#NOT_RUN[@]} = 0 ] || { echo "NOT RUN, ${#NOT_RUN[@]} lists of planted faults (MAKERS=$MAKERS):"; printf '  %s\n' "${NOT_RUN[@]}"; }
}
