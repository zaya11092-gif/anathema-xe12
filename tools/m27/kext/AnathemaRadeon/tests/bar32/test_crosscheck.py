# SPDX-License-Identifier: MIT
"""Synthetic end-to-end fixtures for crosscheck.py. No live collectors or boot media."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
MIB = 1 << 20
GIB = 1 << 30
WIDTH = 32 * GIB
BASE = 64 * GIB
MARKER = "synthetic-private-marker"
SOURCE = "source=macOS-IORegistry sampled_utc=Tue Dec 29 12:34:56 2026"
HEADER = "anathema-xboot boot log\n"
HOPS = "((2, 0, 0), 1000000000, 17ffffffff), ((0, 1, 0), 1000000000, 17ffffffff)"
PREFLIGHT = ("BAR32 preflight 03:00.0 1002:744c BAR0 base=0x1000000000 bytes=34359738368 "
             f"code=15 bridges=[{HOPS}]\n")
PRESERVED = "rebar 03:00.0 1002:744c: BAR0 preserved 32768 MiB at 0x1000000000 (BAR32)\n"
FINAL = "BAR32 final readback OK before ExitBootServices\n"
FOOTER = "leaving boot services next\n"
BOOT = HEADER + PREFLIGHT + PRESERVED + FINAL + FOOTER


def report(bus=3, slot=0, base=BASE, width=WIDTH, size5=MIB, include2=True, include4=False):
    """Construct the collector's printed format independently of its registry parser."""
    bdf = (bus << 16) | (slot << 11)

    def bar(number, start, length, space):
        tag = (space << 24) | bdf | (0x10 + number * 4)
        return (f"BAR{number} base=0x{start:016x} last=0x{start+length-1:016x} "
                f"bytes={length} tag=0x{tag:08x}")

    exact = width == WIDTH
    fits = width >= 0x5ffff2800
    status = size5 >= 0x58188
    lines = [
        SOURCE,
        f"pci=1002:744c revision=c8 subsystem=1eae:7901 class=030000 bdf={bus:02x}:{slot:02x}.0",
        bar(0, base, width, 0xc3),
        bar(2, 192 * GIB, 2 * MIB, 0xc3) if include2 else "BAR2=unreported",
    ]
    if include4:
        lines.append(bar(4, 0xd0000000, MIB, 0x82))
    lines.extend([
        bar(5, 0xe0000000, size5, 0x82),
        "AAPL,boot-display=absent iommu-parent=present (property presence only)",
        f"BAR0_exact_32GiB={'yes' if exact else 'no'} discovery_offsets={'fit' if fits else 'outside'} "
        f"BAR5_status_offsets={'fit' if status else 'outside'}",
        "scope=published-ranges-only decode=unknown discovery_read=untested DMA=untested",
        "result=" + ("published-32GiB" if exact and status else "outside-trial-criteria"),
    ])
    return "\n".join(lines) + "\n"


def change(text, before, after):
    assert text.count(before) == 1, before
    return text.replace(before, after)


def collector_cases(boot):
    good = report()
    yield "complete evidence", boot, good, 0
    yield "no BAR2 assignment", boot, report(include2=False), 0
    yield "optional memory BAR4", boot, report(include4=True), 0
    yield "other placement", boot, report(base=96*GIB), 1
    yield "different bus", boot, report(bus=4), 1
    yield "different slot", boot, report(slot=1), 1
    for width in (256*MIB, 16*GIB, 64*GIB):
        yield f"OS width {width}", boot, report(width=width), 1
    yield "short BAR5", boot, report(size5=MIB//4), 1
    yield "missing OS evidence", boot, "", 2
    yield "inconclusive collector", boot, SOURCE+"\nresult=inconclusive reason=no-target\n", 2
    yield "combined reports", boot, good+good, 2
    yield "improper BAR0 width", boot, report(width=24*GIB), 2
    yield "misaligned BAR0", boot, report(base=BASE+4096), 2
    yield "overlap with BAR2", boot, report(base=192*GIB), 2
    yield "OS truncation", boot, good[:-8], 2
    yield "unrelated output", boot, MARKER+"\n", 2
    for name, before, after in (
        ("stdin input", SOURCE, "source=stdin (unverified input)"),
        ("bad sample time", SOURCE, "source=macOS-IORegistry sampled_utc="),
        ("weekday mismatch", "Tue Dec", "Sun Dec"),
        ("truncated time", "12:34:56", "1:3:5"),
        ("missing scope", good.splitlines()[-2]+"\n", ""),
        ("inconsistent verdict", "result=published-32GiB", "result=outside-trial-criteria"),
        ("stale BAR0 tag", "0xc3030010", "0xc3040010"),
        ("stale BAR5 tag", "0x82030024", "0x82030124"),
        ("truncated row", "34359738368 tag=0xc3030010", "34359738368 tag=0x"),
        ("incorrect inclusive end", "0x00000017ffffffff", "0x0000001800000000"),
        ("false count", "bytes=34359738368", "bytes=268435456"),
        ("wrong size summary", "BAR0_exact_32GiB=yes", "BAR0_exact_32GiB=no"),
        ("wrong status summary", "BAR5_status_offsets=fit", "BAR5_status_offsets=outside"),
        ("duplicate BAR0", good.splitlines()[2], "\n".join([good.splitlines()[2]]*2)),
        ("unexpected text", "0xc3030010", MARKER),
    ):
        yield name, boot, change(good, before, after), 2


def boot_cases():
    mac = report()
    other = ("rebar 75:00.0 1002:13c0: BAR0 256 MiB, small enough for macOS, left alone\n"
             "rebar 08:00.0 10de:2f04: BAR0 256 MiB, small enough for macOS, left alone\n")
    yield "mixed graphics", change(BOOT, PRESERVED, other+PRESERVED), mac, 0
    yield "unrelated display records", HEADER+other+FOOTER, mac, 2
    yield "irrelevant lines redacted", HEADER+MARKER+"\n"+PREFLIGHT+PRESERVED+FINAL+FOOTER, mac, 0
    yield "CRLF", BOOT.replace("\n", "\r\n"), mac.replace("\n", "\r\n"), 0
    yield "single-digit day", BOOT, mac.replace("Tue Dec 29", "Mon Jan  5"), 0
    yield "wrong second XTX", change(BOOT, FINAL, "rebar 05:00.0 1002:744c: BAR2 small\n"+FINAL), mac, 1
    yield "STOP with incomplete OS evidence", BOOT+"BAR32 STOP: code 8\n", "", 1
    yield "new preflight without final block", BOOT+PREFLIGHT+"partial\n", mac, 2
    yield "sizing estimate only", change(BOOT, PRESERVED, "pci64: 03:00.0 BAR0 stays 32768 MiB\n"), mac, 2
    yield "bare CR in record", BOOT.replace("MiB", "MiB\r"), mac, 2
    yield "NUL in record", BOOT.replace("MiB", "MiB\x00"), mac, 2
    yield "oversized report", BOOT, mac + "\n"*16384, 2
    moved = BOOT.replace("03:00.0", "57:11.0")
    yield "same changed BDF", moved, report(bus=0x57, slot=0x11), 0
    yield "missing boot evidence", "", mac, 2
    yield "two boots", BOOT+BOOT, mac, 2
    yield "duplicate triplet", HEADER+(PREFLIGHT+PRESERVED+FINAL)*2+FOOTER, mac, 2
    yield "preserved before preflight", HEADER+PRESERVED+PREFLIGHT+FINAL+FOOTER, mac, 2
    yield "premature final line", HEADER+PREFLIGHT+FINAL+PRESERVED+FOOTER, mac, 2
    yield "ordinary stop addresses", HEADER+"stops (pa, J/R/P/A): [0, 0, 0, 0] stage L0\n"+BOOT[len(HEADER):], mac, 0
    yield "wrong preflight code", change(BOOT, "code=15", "code=8"), mac, 1
    yield "wrong preflight size", change(BOOT, "bytes=34359738368", "bytes=268435456"), mac, 1
    yield "wrong preflight board", change(BOOT, PREFLIGHT, PREFLIGHT.replace("744c", "13c0")), mac, 1
    yield "loader status note", change(BOOT, FINAL,
        "pci64: BAR32 checked firmware route, npci=0x1000, no sizing writes\n"+FINAL), mac, 0
    yield "appended preflight", BOOT+PREFLIGHT, mac, 2
    yield "stale stop appended", BOOT+"BAR32 STOP: XTX assignment changed at handoff\n" \
        "No kernel started. Returning to boot manager in 12 seconds.\n", mac, 1
    yield "early diagnostic only", PREFLIGHT, mac, 2
    yield "other BAR action", change(BOOT, FINAL, "rebar 03:00.0 1002:744c: BAR2 small enough\n"+FINAL), mac, 0
    yield "other card on same BDF", change(BOOT, FINAL, "rebar 03:00.0 10de:2f04: BAR0 256 MiB\n"+FINAL), mac, 1
    yield "hidden resize", change(BOOT, FINAL, "   rebar 03:00.0 1002:744c:  BAR0 32 GiB -> 256 MiB\n"+FINAL), mac, 1
    yield "hidden duplicate", change(BOOT, FINAL, "  "+PRESERVED+FINAL), mac, 2
    yield "loader wrong function", BOOT.replace("03:00.0", "03:00.1"), mac, 1
    for label, hops, status in (
        ("empty", "", 2), ("redacted", "...", 2), ("broken", "((0, 1, 0), 6871", 2),
        ("wrong order", "((0, 1, 0), 1000000000, 17ffffffff), "+HOPS, 1),
        ("narrow", "((1, 1, 0), 1000000000, 17ffefffff)", 1),
        ("begins too late", "((1, 1, 0), 1000100000, 17ffffffff)", 1),
        ("misaligned window", "((1, 1, 0), 1000000000, 17fffffffe)", 2),
        ("larger window", "((0, 1f, 7), f00000000, 18ffffffff)", 0),
        ("invalid slot", "((0, 20, 0), 1000000000, 17ffffffff)", 1),
    ):
        yield "bridges "+label, change(BOOT, HOPS, hops), mac, status
    for base, target, status in (
        ("1800000000", "1fffffffff", 0),
        ("0", "7ffffffff", 1),
        ("fffffff800000000", "ffffffffffffffff", 1),
    ):
        alt = BOOT.replace("1000000000", base).replace("17ffffffff", target)
        yield "alternate base "+base, alt, report(base=int(base, 16)), status
    yield "log ends mid-footer", BOOT[:-8], mac, 2
    for key, line in (("header", HEADER), ("preflight", PREFLIGHT), ("preserved", PRESERVED),
                      ("final", FINAL), ("footer", FOOTER)):
        yield f"missing {key}", change(BOOT, line, ""), mac, 2
        yield f"duplicate {key}", change(BOOT, line, line*2), mac, 2
        yield f"truncated {key}", change(BOOT, line, line[:-5]+"\n"), mac, 2
    for key, line in (("stop", "BAR32 STOP "+MARKER+"\n"),
                      ("explicit failure", "anathema-xboot: macOS was not started: "+MARKER+"\n")):
        yield f"{key} before preserved", change(BOOT, PRESERVED, line+PRESERVED), mac, 1
        yield f"{key} after final", change(BOOT, FINAL, FINAL+line), mac, 1
        yield f"{key} followed by retry", HEADER+line+BOOT, mac, 1
    for key, line in (
        ("panic", "anathema-xboot: panicked at "+MARKER),
        ("copy check", "copies: stopped before macOS"),
        ("shutdown", MARKER+": powering off (ResetType::SHUTDOWN)"),
        ("stop", "BAR32 STOP "+MARKER),
        ("not started", "anathema-xboot: macOS was not started: "+MARKER),
        ("rollback", "update 2 did not start 3 times: going back to 1"),
        ("collection rollback", "the kext collection of 2 is damaged: going back to 1"),
    ):
        yield f"{key} after footer", BOOT+line+"\n", mac, 1
    for name, old, new in (
        ("preserved BDF mismatch", "03:00.0", "04:00.0"),
        ("preserved base mismatch", "0x1000000000", "0x1800000000"),
        ("preserved width mismatch", "32768 MiB", "256 MiB"),
    ):
        yield name, change(BOOT, PRESERVED, change(PRESERVED, old, new)), mac, 1


def main():
    script = HERE / "crosscheck.py"
    if not script.is_file():
        raise SystemExit("missing crosscheck.py")
    totals = [0, 0, 0]
    failures = 0
    with tempfile.TemporaryDirectory(prefix="synthetic-", dir=HERE) as tmp:
        folder = Path(tmp)
        bootfile = folder / (MARKER+"-boot")
        osfile = folder / (MARKER+"-report")
        env = dict(TMPDIR=tmp, TMP=tmp, TEMP=tmp, LC_ALL="C")
        for name, boot, mac, expected in (*collector_cases(BOOT), *boot_cases()):
            totals[expected] += 1
            bootfile.write_bytes(boot.encode("ascii"))
            osfile.write_bytes(mac.encode("ascii"))
            result = subprocess.run([sys.executable, "-IB", str(script), str(bootfile), str(osfile)],
                                    cwd=folder, env=env, capture_output=True, text=True, timeout=5)
            text = result.stdout+result.stderr
            if any(s in text for s in (MARKER, tmp, HEADER.strip(), "Traceback (")):
                print(name, "unexpected raw data or diagnostic traceback")
                failures += 1
            elif result.returncode != expected:
                print(name, "expected", expected, "got", result.returncode)
                failures += 1
            elif ("result="+("OK", "REJECT", "UNCERTAIN")[expected] not in text.split()
                  or "hardware_access=none" not in text.split()
                  or "same_boot=unverified" not in text.split()
                  or (not expected and "bytes=34359738368 code=15" not in text)):
                print(name, "missing verdict or scope")
                failures += 1
        bootfile.write_text(BOOT, encoding="ascii")
        osfile.write_text(report(), encoding="ascii")
        link = folder / "link"
        link.symlink_to(bootfile)
        invalid = folder / "non-utf8"
        invalid.write_bytes(b"\xff" + BOOT.encode("ascii"))
        for path in (link, folder, folder / "missing", invalid):
            totals[2] += 1
            result = subprocess.run([sys.executable, "-IB", str(script), str(path), str(osfile)],
                                    cwd=folder, env=env, capture_output=True, text=True, timeout=5)
            if (result.returncode != 2 or "result=UNCERTAIN" not in result.stdout or
                    result.stderr or tmp in result.stdout):
                print("file handling failure")
                failures += 1
    print("Synthetic cross-checks", sum(totals), "expected exits 0/1/2", totals, "failures", failures)
    raise SystemExit(bool(failures))


if __name__ == "__main__":
    main()
