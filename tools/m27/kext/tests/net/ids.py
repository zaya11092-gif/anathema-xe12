#!/usr/bin/env python3
"""Compare the ids a network driver's start() takes (kDevices) with those its Info.plist makes macOS offer it (IOPCIMatch).
An id in only one of the two is a card that never works. Usage: ids.py [folder with the drivers]"""
import re, sys
from pathlib import Path

root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent.parent
VENDOR = {"BGE": 0x14e4}   # tables with device ids only
wrong = 0
for drv in ("BGE", "RE", "MSK"):
    d = root / f"Anathema{drv}"; src = re.sub(r"/\*.*?\*/|//[^\n]*", "", (d / f"Anathema{drv}.cpp").read_text(), flags=re.S)
    table = re.search(r"kDevices\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1)
    if drv in VENDOR: ours = [(VENDOR[drv], int(x, 16)) for x in re.findall(r"0x[0-9a-f]{4}\b", table)]
    else: ours = [(int(v, 16), int(i, 16)) for v, i in re.findall(r"\{\s*(0x\w+)\s*,\s*(0x\w+)", table)]
    words = re.findall(r"0x[0-9a-fA-F]{8}\b", re.search(r"<key>IOPCIMatch</key>\s*<string>(.*?)</string>", (d / "Info.plist").read_text(), re.S).group(1))
    macos = [(int(w, 16) & 0xffff, int(w, 16) >> 16) for w in words]
    odd = set(ours) ^ set(macos); twice = len(ours) != len(set(ours)) or len(macos) != len(set(macos)); bad = bool(odd) or twice or not ours; wrong += bad
    print(f"{'FAIL' if bad else 'ok  '}  Anathema{drv}: {len(ours)} ids" + (f", in one place only: {', '.join(f'{v:04x}:{i:04x}' for v, i in sorted(odd))}" if odd else "") + (", one is there twice" if twice else ""))
sys.exit(wrong != 0)
