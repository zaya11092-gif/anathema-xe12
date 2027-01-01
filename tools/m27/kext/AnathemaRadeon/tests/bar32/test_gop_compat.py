# SPDX-License-Identifier: MIT
"""Synthetic v2 log compatibility. This does not evaluate display ownership."""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
fixtures = runpy.run_path(str(HERE / "test_crosscheck.py"))
BOOT = fixtures["BOOT"]
PRE = fixtures["PREFLIGHT"]
KEEP = fixtures["PRESERVED"]
FINAL = fixtures["FINAL"]
GOPS = (
    "gop 0: no path, 1920x1080 stride 1920 at 0xd0000000, 8294400 bytes\n"
    "gop 1: a path to no PCI function, no 32-bit framebuffer\n"
    "gop 2: 75:00.0 1002:13c0, 1920x1080 stride 1920 at 0xd0000000, 8294400 bytes\n"
    "gop 3: 03:00.0 1002:744c, no 32-bit framebuffer\n"
    "gop 4: 07:00.0 10de:2f04, no 32-bit framebuffer\n"
)
DISPLAY = "boot display (75, 0, 0), GOP 2, device path: private-synthetic-marker\n"
CONFIG = "XTX config command=0x6 memory_decode=true BAR2=0x3000000000 BAR5=0xe0000000\n"
STOP = ("BAR32 STOP: XTX BAR0 code 8 (256 MiB). Need 32768 MiB.\n"
        "No kernel started. Returning to boot manager in 12 seconds.\n")
V2 = BOOT.replace(PRE, DISPLAY + GOPS + PRE).replace(KEEP, CONFIG + KEEP)
CASES = [
    ("complete v2", V2, 0),
    ("pathless console", BOOT.replace(PRE, GOPS + PRE), 0),
    ("moved 610M", V2.replace("75:", "72:").replace("(75,", "(72,"), 0),
    ("unrelated device resize", V2.replace(KEEP, KEEP +
     "rebar 07:00.0 10de:2f04: BAR1 16 GiB -> 256 MiB at 0x2000000000\n"), 0),
    ("early stop", GOPS + STOP, 1),
    ("old success then early stop", V2 + GOPS + STOP, 1),
    ("display changed", V2.replace(FINAL, "BAR32 STOP: The boot display changed while it was set up\n"), 1),
    ("interrupted retry", V2 + GOPS, 2),
    ("no final marker", V2.replace(FINAL, ""), 2),
    ("missing preservation", V2.replace(KEEP, ""), 2),
    ("no complete attempt", DISPLAY + GOPS + CONFIG, 2),
    ("GOP is not allocation evidence", V2.replace(PRE, ""), 2),
]


def main():
    with tempfile.TemporaryDirectory(dir=HERE, prefix="synthetic-gop-") as tmp:
        boot = Path(tmp) / "boot.txt"
        report = Path(tmp) / "registry.txt"
        report.write_text(fixtures["report"](), encoding="ascii")
        for label, data, expected in CASES:
            boot.write_text(data, encoding="ascii")
            result = subprocess.run(
                [sys.executable, "-IB", HERE / "crosscheck.py", boot, report],
                cwd=tmp, capture_output=True, text=True, timeout=5,
            )
            verdict = ("OK", "REJECT", "UNCERTAIN")[expected]
            if (result.returncode != expected or result.stderr
                    or "result=" + verdict not in result.stdout.split()
                    or "hardware_access=none" not in result.stdout.split()
                    or any(s in result.stdout for s in ("private-synthetic-marker", "gop ", "XTX config"))):
                raise SystemExit("Failed synthetic case " + label)
    print(f"Passed {len(CASES)} synthetic v2 GOP cases (4 OK, 3 REJECT, 5 UNCERTAIN)")


if __name__ == "__main__":
    main()
