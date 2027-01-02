#!/bin/bash
# chips_test.sh: the chips in the kexts' Info.plist are the ones of shared/xe_chips.h, and no driver file has an id of its own.
set -euo pipefail
cd "$(dirname "$0")/../.."
want=$(sed -n '/kXeChips\[\]/p' shared/xe_chips.h | grep -oE '0x[0-9a-f]{4}' | sed 's/$/8086/' | sort | tr '\n' ' ')
[ -n "$want" ] || { echo "no list"; exit 1; }
python3 -I - "$want" <<'P'
import plistlib, sys
want = sorted(sys.argv[1].split()); bad = 0
def ids(s): return sorted(x.split("&")[0].lower() for x in s.split())
def look(kext, names):
    global bad
    p = plistlib.load(open(kext + "/Info.plist", "rb"))["IOKitPersonalities"]
    for n in names:
        e = p[n]; key = "IOPCIPrimaryMatch" if "IOPCIPrimaryMatch" in e else "IOPCIMatch"
        if ids(e[key]) != want: print(f"{kext} {n}: {ids(e[key])}, the list has {want}"); bad = 1
    for n, e in p.items():
        if n not in names and any(w in str(e).lower() for w in want): print(f"{kext} {n} names one of these chips too"); bad = 1
look("AnathemaXe", ["AnathemaXe"]); look("AnathemaAccel", ["AnathemaAGDCIntelXe", "AnathemaAccelIntelXe"])
sys.exit(bad)
P
if grep -nE '0xa7a[8d]' AnathemaXe/*.cpp AnathemaXe/*.inc AnathemaAccel/*.cpp AnathemaAccel/*.h AnathemaFB/AnathemaFB.cpp AnathemaFB/hw_*.cpp AnathemaFB/probe_policy.h; then echo "an id outside shared/xe_chips.h"; exit 1; fi
echo "xe chips: ok"
