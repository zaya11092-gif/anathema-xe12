#!/bin/bash
# Who holds whom when the driver goes: the controller's own start (up to the hardware), CoreCapture, teardown and free, taken out of the
# source, against counted references. Nothing may be left, or macOS refuses to unload the kext. SPDX-License-Identifier: BSD-3-Clause
# test_unload.sh FOLDER-FOR-THE-PROGRAM [COMPILER FLAGS]; SRC, ISRC, OSRC=FILE another AnxWiFiController.cpp, AnxStaInterface.cpp, anx_sleep_open.h; test_unload.sh FOLDER mutants
# the family's own leak (the reporter) is part of the model, so the leak checker must not judge: the test counts by itself
export ASAN_OPTIONS=detect_leaks=0
set -e; cd "$(dirname "$0")"; t=$1; shift; src=${SRC:-../src/AnxWiFiController.cpp} isrc=${ISRC:-../src/AnxStaInterface.cpp} osrc=${OSRC:-../include/anx_sleep_open.h}
body() { awk -v f="$2" 'index($0, f) == 1 {on=1} on {print} on && /^}/ {n++; exit} END {exit !n}' "$1"; }
if [ "$1" = mutants ]; then
	. ../../AnathemaWiFi/test/judge.sh; NOTICED="$NOTICED|^unload: line "
	i=0; missed=0; mkdir -p "$t/m0"
	bash ./test_unload.sh "$t/m0" -fsanitize=address,undefined || { echo "the test fails without a mutant: nothing below would mean anything"; exit 1; }
	while IFS='|' read -r what edit; do
		i=$((i + 1)); mkdir -p "$t/m$i"; v=SRC f=$src
		case $edit in I:*) v=ISRC f=$isrc ;; O:*) v=OSRC f=$osrc ;; esac; edit=${edit#[IO]:}; perl -0pe "$edit" "$f" > "$t/m$i/m.cpp"
		cmp -s "$f" "$t/m$i/m.cpp" && { echo "mutant $i changes nothing: $what"; missed=$((missed + 1)); continue; }
		if ! env $v="$t/m$i/m.cpp" bash ./test_unload.sh "$t/m$i" -fsanitize=address,undefined -Wno-unused -DBUILD_ONLY > "$t/m$i/out" 2>&1; then
			echo "mutant $i does not compile: $what"; missed=$((missed + 1)); continue; fi
		if judge "$i: $what" "$t/m$i/out" 60 "$t/m$i/test_unload"; then echo "caught $i: $what: $SEEN"; else missed=$((missed + 1)); fi
	done <<'M'
log pipe owned by the controller|s/(logPipe = anx_CCPipe_withOwnerNameCapacity\()pipeHome/${1}this/
data pipe owned by the controller|s/(dataPipe = anx_CCPipe_withOwnerNameCapacity\()pipeHome/${1}this/
the timers on the queue the family uses|s/withOwnerNameCapacity\(pipeHome, owner, "StateSnapshots"/withOwnerNameCapacity(bus, owner, "StateSnapshots"/
pipes stopped by hand after terminate(), as before|s/\tterminate\(\); [^\n]*\n/\tIOService *u[2] = { user[0], user[1] };\n\tterminate();\n\tfor (auto *s : u)\n\t\tif (s)\n\t\t\tanx_CCPipe_stopPipe(OSDynamicCast(CCPipe, s));\n/; s/(\tfor \(auto &u : user\)\n\t\tif \(IOService \*s = u\) \{\n.*?\t\t\}\n)(.*?\tterminate\(\);\n)/$2$1/s
pipes stopped by hand instead of closed|s/\t\t\tclose\(s\);/\t\t\tanx_CCPipe_stopPipe(OSDynamicCast(CCPipe, s));/
capture of a waiting report left|s/\t\t\tanx_CCPipe_releaseCapture\(\(CCPipe \*\)s\);\n//
capture taken from the first pipe only|s/\t\t\tanx_CCPipe_releaseCapture\(\(CCPipe \*\)s\);\n/\t\t\tif (s == user[0])\n\t\t\t\tanx_CCPipe_releaseCapture((CCPipe *)s);\n/
pipes never closed|s/\t\t\tclose\(s\);/\t\t\t(void)s;/
only one pipe closed|s/\t\t\tclose\(s\);/\t\t\t{ close(s); break; }/
pipes not kept open|s/if \(!open\(s\)\)/if (false)/
their owner takes one user only|s/for \(auto &u : user\)\n\t\tif \(forClient && !u\)/for (auto &u : user)\n\t\tif (forClient \&\& !u \&\& !user[0])/
their owner forgets no user|s/(\t\tif \(u == forClient\) \{\n)\t\t\tu = nullptr;\n/$1/
pipes never ended|s/\tif \(home\)\n\t\thome->end\(\);\n//
pipes ended before the family lets go of the controller|s/(\tsuper::free\(\);\n\tOSSafeReleaseNULL\(wrapper\);.*?)(\tif \(home\)\n\t\thome->end\(\);\n)/$2$1/s
their owner left after a failed start|s/\tterminate\(\); [^\n]*\n//
their owner not released|s/\tOSSafeReleaseNULL\(home\);\n//
their loop not released|s/\tOSSafeReleaseNULL\(loop\);\n//
data pipe never started|s/started = pipeHome->startPipe\(dataPipe\);/started = true;/
reporter keeps its stream|s/\tif \(reporter\)\n\t\tanx_CCFaultReporter_freeResources\(reporter\);\n//
reporter emptied before the base is done|s/\tsuper::free\(\);\n(.*?)(\tif \(reporter\)\n\t\tanx_CCFaultReporter_freeResources\(reporter\);\n)/$2\tsuper::free();\n$1/s
log stream not released|s/\tOSSafeReleaseNULL\(ls\);\n//
data pipe not released|s/\tOSSafeReleaseNULL\(dp\);\n//
wrapper not released|s/\tOSSafeReleaseNULL\(wrapper\);\n//
work queue not released|s/\tOSSafeReleaseNULL\(q\);\n//
family's pipes left as they are|s/\t\tterminatePipes\(this\);[^\n]*\n//
family's pipes ended after its stop|s/(\t\tterminatePipes\(this\);[^\n]*\n)((?:[^\n]*\n)*?\t\tsuper::stop\(provider\);\n)/$2$1/
agent keeps the log stream|s/\t\t\tanx_IO80211RNGAgent_freeResources\(rng\);\n//
no wait before the family's pipes end|s/\t\tanxSleepOpen\(wq, kPipeNotifyMs \+ 200\);\n(\t\tterminatePipes)/$1/
the wait is shorter than the timer|s/kPipeNotifyMs \+ 200/kPipeNotifyMs - 200/g
glue left alone|I:s/\t\twl->runAction\(emptyGlue, glue\);/\t\t(void)0;/
glue emptied with the gate open|I:s/wl->runAction\(emptyGlue, glue\)/emptyGlue(glue, 0, 0, 0, 0)/
glue taken apart before its queued stop|I:s/!anxLoopTurn\(wl\)/false/
glue reference not given back|I:s/\tglue->release\(\);\n//
sleeps with the gate closed|O:s/IOCommandGate \*gate = wl && wl->inGate\(\) \?/IOCommandGate *gate = false ?/
does not wait for the marker|O:s/\(\(IOInterruptEventSource \*\)marker\)->interruptOccurred\(nullptr, nullptr, 0\);/(void)marker;/
gate source left on the loop|O:s/\tif \(g\)\n\t\twl->removeEventSource\(gate\);\n//
the timer of an asked move not switched off first|s/lqmTimer, moveTimer \}/lqmTimer }/
the timer of an asked move left on the queue|s/\t\twq->removeEventSource\(moveTimer\);\n//
the timer of an asked move not released|s/\t\tOSSafeReleaseNULL\(moveTimer\);\n//
log pipe released twice|s/\tOSSafeReleaseNULL\(lp\);\n/\tlp->release();\n\tOSSafeReleaseNULL(lp);\n/
M
	echo "unload mutants: $i tried, $missed missed"; exit $((missed != 0))
fi
# only the kernel's linker would miss it: a class that is declared and never defined
for c in $(sed -n 's/^	OSDeclareDefaultStructors(\(.*\))$/\1/p' ../include/AnxWiFiController.h ../include/AnxStaInterface.h); do
  grep -q "^OSDefineMetaClassAndStructors($c," "$src" "$isrc" || { echo "class $c has no OSDefineMetaClassAndStructors"; exit 1; }; done
grep -v '^#' "$osrc" > "$t/sleep_open.inc"
{ grep '^enum { kPipeNotifyMs' "$src" || true; body "$isrc" 'static IOReturn emptyGlue(' || true; body "$isrc" 'static void endGlue(' || true; body "$isrc" 'void AnxStaInterface::stop('
  body "$isrc" 'void AnxStaInterface::free('
  body "$src" 'static void terminatePipes(' || true
  for f in 'AnxPipeHome *AnxPipeHome::on(' 'void AnxPipeHome::free(' 'bool AnxPipeHome::handleOpen(' \
    'void AnxPipeHome::handleClose(' 'bool AnxPipeHome::handleIsOpen(' 'bool AnxPipeHome::startPipe(' 'void AnxPipeHome::end('; do body "$src" "$f"; done
  body "$src" 'void AnxWiFiController::free('; body "$src" 'bool AnxWiFiController::createWorkQueue('; body "$src" 'bool AnxWiFiController::createCoreCapture('
  body "$src" 'IO80211FaultReporter *AnxWiFiController::getFaultReporterFromDriver('
  body "$src" 'bool AnxWiFiController::start(' | sed '/^	evSource = IOInterruptEventSource/,$d'; printf '\treturn true;\n}\n'
  body "$src" 'IOReturn AnxWiFiController::quietGated(' || true
  body "$src" 'bool AnxWiFiController::teardown('; } > "$t/unload.inc"
only=; for f in "$@"; do [ "$f" = -DBUILD_ONLY ] && only=1; done
${CXX:-clang++} -std=gnu++17 -Wall -Werror -g "$@" -I"$t" test_unload.cpp -o "$t/test_unload"
[ -n "$only" ] || "$t/test_unload"
