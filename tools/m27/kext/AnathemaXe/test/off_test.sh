#!/bin/bash
# off_test.sh: without its switch (boot-arg anametal, and AnathemaXe among macOS's drivers) nothing of ours treats AnathemaXe's chips differently
# from the time before AnathemaXe. Runs AnathemaFB::probe, AnathemaAGDC::start and AnathemaGA's start up to its decision, cut out of the
# sources, behind the match entries of AnathemaAccel's Info.plist. SRC=FOLDER: another version of the kext sources. PRINT=1: only its answers
# (off_test.cpp has those of e3c273b7, the last commit without AnathemaXe). Touches no hardware. SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")"; S=${SRC:-$(cd ../.. && pwd)}
O=$(mktemp -d); trap 'rm -r "$O"' EXIT
cut_out() {      # FILE FIRST-LINE LAST-LINE
	sed -n "/$2/,/$3/p" "$S/$1" > "$O/one"; [ -s "$O/one" ] || { [ "${4:-}" = maybe ] && return; echo "off_test: no $2 in $1"; exit 1; }; cat "$O/one"
}
grep '^enum FBKind {.*};$' "$S/AnathemaFB/hw.h" > "$O/kinds.inc"
cut_out AnathemaFB/hw_intel.cpp '^FBKind intelKind' '^}' > "$O/fb.inc"
for f in metalArg xeScreenArg; do cut_out AnathemaFB/AnathemaFB.cpp "^static uint32_t $f()" '^}' maybe >> "$O/fb.inc"; done
cut_out AnathemaFB/AnathemaFB.cpp '^IOService \*AnathemaFB::probe(' '^}' >> "$O/fb.inc"
cut_out AnathemaAccel/AnathemaAccel.cpp '^bool AnathemaAGDC::start(' '^}' > "$O/agdc.inc"
{ echo 'static uintptr_t startOn(void *self, uintptr_t provider)'; echo '{'; echo '	AnathemaGA *ga = (AnathemaGA *)self; GAState &st = ga->st;'
  cut_out AnathemaAccel/AnathemaGA.cpp '^	IOPCIDevice \*pci = OSDynamicCast(IOPCIDevice, (IOService \*)provider);' '^	st.vblPeriodNS = '; echo '	return true;'; echo '}'; } > "$O/ga.inc"
for h in $(grep -hoE '^#include <[^>]*/[^>]*>' "$S"/shared/xe_*.h "$S"/shared/radeon_desk.h 2>/dev/null | sed 's/.*<//; s/>//' | sort -u); do mkdir -p "$O/kit/$(dirname "$h")"; : > "$O/kit/$h"; done
# which class an entry of the Info.plist offers a chip to: 1 without, 2 with the mark of AnathemaHSW on the device
python3 -I - "$S" > "$O/match.inc" <<'P'
import plistlib, sys
P = plistlib.load(open(sys.argv[1] + "/AnathemaAccel/Info.plist", "rb"))["IOKitPersonalities"].values()
known = {"IOPCIMatch", "IOPCIPrimaryMatch", "IOPCIClassMatch", "IOPropertyExistsMatch", "IOProviderClass", "IOClass", "IOMatchCategory", "IOProbeScore", "CFBundleIdentifier", "IOAccelDisplayPipeCapabilities"}
def hit(words, value):
    return any(value & int((w + "&0xffffffff").split("&")[1], 0) == int(w.split("&")[0], 0) for w in words.split())
def offered(cls, dev, marked):
    for e in P:
        if e["IOClass"] != cls or e["IOProviderClass"] != "IOPCIDevice": continue
        if not hit(e.get("IOPCIMatch", e.get("IOPCIPrimaryMatch", "0&0")), dev << 16 | 0x8086): continue
        if not hit(e.get("IOPCIClassMatch", "0&0"), 0x03000000): continue
        if e.get("IOPropertyExistsMatch") and not (marked and e["IOPropertyExistsMatch"] == "AnathemaIntelGPU"): continue
        assert set(e) <= known, set(e) - known
        return True
    return False
for dev in (0xa7ad, 0xa7a8, 0x0412, 0x3e92):
    for m in (0, 1): print("{0x%04x, %d, %d, %d}," % (dev, m, offered("AnathemaAGDC", dev, m), offered("AnathemaGA", dev, m)))
P
id=$(python3 -I -c 'import plistlib, sys; print(plistlib.load(open(sys.argv[1], "rb"))["CFBundleIdentifier"])' ../Info.plist)
${CXX:-clang++} -std=gnu++17 -g -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=vptr -DANA_METAL_MARK='"0123456789abcdef"' -DXE_BUNDLE="\"$id\"" -I"$O" -I"$O/kit" -I"$S" -o "$O/t" off_test.cpp
ASAN_OPTIONS=detect_leaks=1 "$O/t" ${PRINT:+print}
