# judge.sh, for the lists of mutants, sourced: what the run of one mutant says. Caught is only what the test NOTICED: it ended red and said why.
# A run that was cut short or died without a word shows nothing about the mutant; the lists used to count both as caught.
#	VARIABLES=... judge WHAT LOG SECONDS COMMAND...		0: noticed, SEEN says by what; 1: not, and it has said so
# SECONDS are the processor's, for a loaded computer is slow and that is no result; by the clock it's five times that, 1500 s at least (CLOCK=).
# A mutant whose fault IS a hang has "(hangs)" at the end of its name, and its list builds it with $(hang "$name" FOLDER): the run then ends by a
# count of its steps (steps.c) and says so. A run that was killed or crashed is never caught, whatever it had said before.
NOTICED='^ *FAIL|^FAULT|^card:|Sanitizer|runtime error|KIT|kit: |complains|fit behind|^UNSET'
# Said of the unchanged driver too (rtw89_os.h: a list's head taken for a packet, only its two links are used): it shows nothing about a mutant.
ALWAYS="rtw89_os\.h:[0-9:]+ runtime error: member access .* 'struct sk_buff'|SUMMARY: UndefinedBehaviorSanitizer: .*rtw89_os\.h:"
judge() {
	local what=$1 log=$2 cpu=$3 clock r; shift 3; clock=${CLOCK:-$((cpu > 300 ? cpu * 5 : 1500))}
	(ulimit -St "$cpu"; exec timeout "$clock" "$@") > "$log" 2>&1; r=$?
	SEEN=$(grep -avE "$ALWAYS" "$log" | grep -aEm1 "$NOTICED" | cut -c1-110)
	[ -z "${JUDGE_LOG:-}" ] || echo "$r $what: $SEEN" >> "$JUDGE_LOG"
	case $r in
	0) echo "NOT caught: $what"; return 1 ;;
	124|137|142|143|152) echo "NO RESULT, ran out of time ($r): $what"; return 1 ;;
	139) echo "NO RESULT, crashed ($r): $what"; return 1 ;;
	esac
	[ -n "$SEEN" ] || { echo "NO RESULT, ended with $r without a word: $what"; return 1; }
} 2> /dev/null
# Before the build of the mutant NAME:	hang NAME FOLDER	sets H (compiler word) and HO (object to link) if the name ends in (hangs), else empties them.
# Every branch of what is built with H is counted, and STEPS of them end the run (steps.c)
hang() {
	H= HO=
	case $1 in *'(hangs)') ;; *) return 0 ;; esac
	[ -f "$2/steps.o" ] || clang -O2 -w -c test/steps.c -o "$2/steps.o" || return 1
	H=-fsanitize-coverage=trace-pc-guard HO=$2/steps.o
}
# The same limit for a test that isn't a mutant's:	atmost SECONDS COMMAND...		its own result, and a line of its own when the time was too short
atmost() {
	local cpu=$1 r=0; shift
	(ulimit -St "$cpu"; exec timeout -s ABRT "${CLOCK:-$((cpu > 300 ? cpu * 5 : 1500))}" "$@") || r=$?
	case $r in 152) echo "FAIL: no end in $cpu s of the processor" ;; 124) echo "NO RESULT, ran out of time by the clock" ;; esac
	return $r
}
