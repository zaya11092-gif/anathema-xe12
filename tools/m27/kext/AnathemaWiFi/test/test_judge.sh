#!/bin/bash
# test_judge.sh: judge.sh over programs that end in every way a mutant may. SPDX-License-Identifier: BSD-3-Clause
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; bad=0
is() {          # EXPECTED RESULT, EXPECTED TEXT, NAME OF THE MUTANT, SECONDS, THE PROGRAM
	local r; judge "$3" "$d/log" "$4" bash -c "$5" > "$d/said"; r=$?
	[ $r = 0 ] && echo "caught: $SEEN" > "$d/said"
	[ $r = "$1" ] && grep -qF -- "$2" "$d/said" || { echo "FAIL judge: '$5' as '$3': $r, $(cat "$d/said")"; bad=1; }
}
is 1 'NOT caught: a' a 9 'echo all ok'
is 0 'caught: FAIL x' a 9 'echo fine; echo "FAIL x"; exit 1'
is 0 'caught: ==1==ERROR: AddressSanitizer' a 9 'echo "==1==ERROR: AddressSanitizer: heap"; kill -ABRT $$'
is 1 'NO RESULT, ran out of time (152): a' a 1 'echo "FAIL y"; while :; do :; done'
is 1 'NO RESULT, crashed (139): a' a 9 'echo "FAIL y"; kill -SEGV $$'
is 1 'NO RESULT, ended with 1 without a word: a' a 9 'echo no idea; exit 1'
is 1 'NO RESULT, ended with 134 without a word: a' a 9 'kill -ABRT $$'
is 1 'NO RESULT, ran out of time (152): a' a 1 'while :; do :; done'
is 1 'NO RESULT, ran out of time (142): a (hangs)' 'a (hangs)' 9 'kill -ALRM $$'
is 1 'NO RESULT, ran out of time (152): a (hangs)' 'a (hangs)' 1 'while :; do :; done'
is 0 'caught: FAIL: no end after' 'a (hangs)' 9 'echo "FAIL: no end after 5 steps of the test"; exit 1'
is 1 'NOT caught: a (hangs)' 'a (hangs)' 9 'true'
most() {        # EXPECTED RESULT, EXPECTED TEXT, SECONDS, THE PROGRAM
	local r=0; atmost "$3" bash -c "$4" > "$d/said" 2>&1 || r=$?
	[ $r = "$1" ] && grep -qF -- "$2" "$d/said" || { echo "FAIL atmost: '$4': $r, $(cat "$d/said")"; bad=1; }
}
most 0 'all ok' 1 'sleep 2; echo all ok'        # slow by the clock only
most 3 'told' 9 'echo told; exit 3'
most 152 'FAIL: no end in 1 s' 1 'while :; do :; done'
export CLOCK=1  # the time by the clock is no result, not even for one that is meant to hang
is 1 'NO RESULT, ran out of time (124): a' a 9 'sleep 9'
is 1 'NO RESULT, ran out of time (124): a (hangs)' 'a (hangs)' 9 'sleep 9'
most 124 'ran out of time by the clock' 9 'sleep 9'
[ $bad = 0 ] && echo "test_judge: ok"; exit $bad
