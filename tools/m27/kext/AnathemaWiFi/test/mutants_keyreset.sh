#!/bin/bash
# mutants_keyreset.sh MAKER DIR OBJS...: each rule about a key number used again taken out once; test/host/test_keyreset must notice
# every time. From run.sh: INC (the forwarding headers)
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
def=$1 dir=$2; shift 2; objs=("$@")
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
bad=0; n=0
try() {         # WHAT, the text, what it becomes
	F=$2 perl -0ne 'exit(index($_, $ENV{F}) < 0)' $B || { echo "mutants_keyreset: '$2' is not in $B"; bad=1; return; }
	F=$2 T=$3 perl -0pe 'substr($_, index($_, $ENV{F}), length $ENV{F}) = $ENV{T}' $B > "$t/$B"
	n=$((n + 1))
	clang++ -std=gnu++17 -O1 -w -fsanitize=address,undefined -fno-access-control -D$def -I"$INC" -I"$t/src/crypto" -I"$t/src/iwl" -I"$t/src/$dir" \
	    "$t/test/host/test_keyreset.cpp" "${objs[@]}" -o "$t/m" || { echo "does not build: $1"; bad=1; cp $B "$t/$B"; return; }
	ASAN_OPTIONS=detect_leaks=0 judge "$1" "$t/out" 300 "$t/m" || bad=1
	cp $B "$t/$B"
}
if [ $def = INTEL ]; then
	B=src/iwl/IwlBackend.cpp
	try 'frames count while the number is shut' '(f[4] & 1) && (gtkShut >> (ch[3] >> 6) & 1)' 'false'
	try 'all numbers are shut' '(gtkShut >> (ch[3] >> 6) & 1)' 'gtkShut'
	try 'the number is never shut' 'gtkShut |= 1u << (idx & 3);' ';'
	try 'the number stays shut' 'gtkShut &= ~(1u << (idx & 3));' ';'
	try 'the numbers never start over' $'\tif (taken)\n\t\tanx_ccmp' $'\tif (false)\n\t\tanx_ccmp'
	try 'a refused key starts them over' $'\tif (taken)\n\t\tanx_ccmp' $'\tif (true)\n\t\tanx_ccmp'
	try 'the start is ignored' 'anx_ccmp_replay_reset(&rxGtk[idx & 3], rsc ? anx_ccmp_pn_le(rsc) : 0);' 'anx_ccmp_replay_reset(&rxGtk[idx & 3], 0);'
	try 'not shut for a new key' $'\t\tgroupShut(idx);\n\t}\n\tint r = sendCmd(WIDE' $'\t}\n\tint r = sendCmd(WIDE'
	try 'not opened after a new key' $'\tif (!pairwise)\n\t\tgroupOpen(idx, rsc, !r);' ''
	try 'opened before the command' $'\t\tgroupShut(idx);\n\t}\n\tint r = sendCmd(WIDE' $'\t\tgroupShut(idx); groupOpen(idx, rsc, true);\n\t}\n\tint r = sendCmd(WIDE'
	try 'a pairwise key goes on with the old numbers' $'\t\tanx_ccmp_replay_reset(&rxPtk, 0);\n\t\tIOSimpleLockUnlock(pnLock);\n\t} else {' $'\t\tIOSimpleLockUnlock(pnLock);\n\t} else {'
	early=$'\tif (ev & ANX_WPA_EV_INSTALL_GTK) {\n\t\tint r = installKey('
	try 'the access point has its answer before the key is in' "$early" $'\tif (ev & ANX_WPA_EV_SEND) { sendEapol(out, outLen, !anx_clear4_tx(&clear4, out, outLen)); ev &= ~ANX_WPA_EV_SEND; }\n'"$early"
	B=src/iwl/gen1/IwlGen1.inc
	try '9260: not shut for a new key' $'\t\tgroupShut(idx);' ''
	try '9260: not opened after a new key' $'\tif (!pairwise)\n\t\tgroupOpen(idx, rsc, !r);' ''
	try '9260: a refused key starts them over' 'groupOpen(idx, rsc, !r);' 'groupOpen(idx, rsc, true);'
	try '9260: a pairwise key goes on with the old numbers' 'anx_ccmp_replay_reset(&rxPtk, 0);' ''
	try 'own keys: nobody waits for the frame in hand' $'\t\twl->runAction([](OSObject *, void *, void *, void *, void *) -> IOReturn { return kIOReturnSuccess; }, target);\n\t\tgroupOpen' $'\t\tgroupOpen'
	try 'own keys: not opened' 'groupOpen(idx, rsc, ok);' ''
else
	B=src/qwx/QwxBackend.cpp
	try 'group frames count while the number is shut' 'keyShut >> k & 1 || ' ''
	try 'pairwise frames count while the key is shut' 'keyShut >> 4 & 1 || ' ''
	try 'all numbers are shut' 'keyShut >> k & 1 || ' 'keyShut || '
	try 'the number is never shut' 'keyShut |= 1u << n;' ';'
	try 'the number stays shut' 'keyShut &= ~(1u << n);' ';'
	try 'the numbers start over at once' $'\t\tkeyShut |= 1u << n;\n\telse\n' $'\t\tkeyShut |= 1u << n;\n'
	try 'the numbers never start over' 'b->startOver((unsigned)(uintptr_t)k, *(uint64_t *)start);' ';'
	try 'the start is ignored' '*(uint64_t *)start);' '0);'
	try 'a refused key starts them over' $'\t\tif (!r) {\n\t\t\tIOSleep(kKeyRestMs);' $'\t\tif (true) {\n\t\t\tIOSleep(kKeyRestMs);'
	try 'the rings are not read' 'b->service(true);' ';'
	try 'no rest for the last frames' 'IOSleep(kKeyRestMs);' ';'
	try 'the first key is shut too' 'const bool again = have.set;' 'const bool again = true;'
	try 'every key counts as the first' 'const bool again = have.set;' 'const bool again = false;'
	try 'a pairwise key does not start them over' $'\t\tjoinEpoch++;\n\t\treturn;' $'\t\treturn;'
	try 'the link stays after a refused group key' $'\t\tif (r) {                                /*' $'\t\tif (false) {                                /*'
	early=$'\tif (ev & ANX_WPA_EV_INSTALL_GTK) {\n\t\tint r = installKey('
	try 'the access point has its answer before the key is in' "$early" $'\tif (ev & ANX_WPA_EV_SEND) { sendEapol(out, outLen, !anx_clear4_tx(&clear4, out, outLen)); ev &= ~ANX_WPA_EV_SEND; }\n'"$early"
	try 'it stays with the front end'\''s supplicant' 'if (r == kWiFiErrIO && linkState == kLinkUp) {  /* as in rekey() */' 'if (false) {'
	try 'it goes after a good key' 'if (r == kWiFiErrIO && linkState == kLinkUp) {  /* as in rekey() */' 'if (linkState == kLinkUp) {'
fi
[ $bad = 0 ] && echo "mutants_keyreset: $def, $n of $n caught"
exit $bad
