# SPDX-License-Identifier: MIT
"""Independent synthetic registry fixtures. No hardware or real registry data."""
from pathlib import Path
import re
from struct import pack
import subprocess

HERE = Path(__file__).resolve().parent
SCRIPT = HERE / "xtx-bar32.pl"
M, G = 1 << 20, 1 << 30
BDF = 3 << 16
MOVED = (0x57 << 16) | (17 << 11)


def cells(tag, base=0, size=0):
    return pack("<5I", tag, base >> 32, base & 0xffffffff, size >> 32, size & 0xffffffff)


def record(bdf=BDF, width=32*G, size5=M, base=64*G, base5=0xe0000000,
           tag0=0xc3, a0=None, a5=None, extra=b"", omit=None, bad=None, braces=False,
           vendor=0x1002, device=0x744c, rev=0xc8, cls=0x030000, sv=0x1eae, sd=0x7901):
    props = {k: pack("<I", v) for k, v in zip(
        ("vendor-id", "device-id", "revision-id", "class-code", "subsystem-vendor-id", "subsystem-id"),
        (vendor, device, rev, cls, sv, sd))}
    bar0 = cells((tag0 << 24) | (bdf if a0 is None else a0) | 0x10, base, width)
    bar5 = cells(0x82000024 | (bdf if a5 is None else a5), base5, size5)
    props.update({"reg": cells(bdf), "assigned-addresses": bar0 + bar5 + extra})
    if bad:
        props.update(bad)
    h = "+-o pci@0  <class IOPCIDevice, synthetic>\n"
    lines = "".join(f'  | "{k}" = <{v.hex()}>\n' for k, v in props.items() if k != omit)
    return h + ("  | {\n" + lines + "  | }\n" if braces else lines)


def cases():
    target = record()
    audio = record(bdf=BDF | 0x100, device=0xab30, cls=0x040300, sv=0x1002, sd=0xab30, rev=0)
    igpu = record(bdf=0x750000, device=0x13c0, sv=0x1043, sd=0x8877, rev=0xc2, width=256*M)
    nv = record(bdf=0x070000, vendor=0x10de, device=0xffff, sv=0x10de, sd=0, width=256*M)
    yield "no adapters", "", 2
    yield "others only", nv+audio+igpu, 2
    yield "single aligned c3", target, 0
    yield "single aligned c2", record(tag0=0xc2), 0
    yield "braced", record(braces=True), 0
    yield "different bus and slot", record(bdf=MOVED), 0
    yield "mixed tree", nv+igpu+target+audio, 0
    yield "mixed small", audio+record(width=256*M)+nv+igpu, 1
    yield "two identities", target+record(bdf=MOVED), 2
    yield "duplicated target", target+target, 2
    yield "old and new width", record(width=256*M)+target, 2
    nested = "".join("  " + ln for ln in target.splitlines(keepends=True))
    yield "child cannot supply assignments", record(omit="assigned-addresses")+nested, 2
    yield "duplicate property", target+'  | "device-id" = <4c740000>\n', 2
    for label, kwargs in (
        ("stale BAR0 only", {"bdf": MOVED, "a0": BDF}),
        ("stale BAR5 only", {"bdf": MOVED, "a5": BDF}),
        ("stale slot", {"a0": BDF | 0x800}),
        ("stale function", {"a5": BDF | 0x100}),
        ("audio function", {"bdf": BDF | 0x100}),
        ("wrong class", {"cls": 0x040300}),
        ("wrong revision", {"rev": 0xce}),
        ("wrong board", {"sd": 0x7902}),
        ("missing board", {"omit": "subsystem-id"}),
        ("missing reg", {"omit": "reg"}),
        ("short reg", {"bad": {"reg": cells(BDF)[:-1]}}),
        ("overlong identity", {"bad": {"vendor-id": pack("<II", 0x1002, 0)}}),
        ("missing BAR5", {"bad": {"assigned-addresses": cells(0xc3030010, 64*G, 32*G)}}),
        ("duplicate BAR0", {"extra": cells(0xc3030010, 64*G, 32*G)}),
        ("duplicate BAR5", {"extra": cells(0x82030024, 0xe0000000, M)}),
        ("tail byte", {"extra": bytes(1)}),
        ("zero base", {"base": 0}),
        ("unaligned BAR0", {"base": 4*G}),
        ("unaligned BAR5", {"base5": 0xe0001000}),
        ("I/O tag", {"tag0": 0x81}),
        ("nonpower BAR5", {"size5": 360840}),
    ):
        yield label, record(**kwargs), 2
    for size, result in ((0, 2), (256*M, 1), (16*G, 1), (24*G, 2), (32*G-1, 2), (32*G+1, 2), (64*G, 1)):
        yield f"BAR0 size {size}", record(width=size), result
    for size, result in ((0, 2), (256*1024, 1), (512*1024, 0)):
        yield f"BAR5 size {size}", record(size5=size), result

    # A subordinate service or nested dictionary cannot supply a PCI assignment.
    assignment = next(s for s in target.splitlines() if '"assigned-addresses"' in s)
    absent = record(omit="assigned-addresses")
    child = '  +-o adapter  <class IOFramebuffer, synthetic>\n  ' + assignment + '\n'
    yield "non-PCI descendant", absent+child, 2
    yield "unrelated child", target+child, 0
    yield "inline dictionary", absent+'  | "metadata" = {'+assignment[4:]+'}\n', 2
    yield "multiline dictionary", absent+'  | "metadata" = {\n  '+assignment+'\n  | }\n', 2
    yield "closed property block", record(omit="assigned-addresses", braces=True)+assignment+'\n', 2
    yield "unclosed property block", record(braces=True).split("  | }")[0], 2
    yield "conflicting second reg", record(bad={"reg": cells(BDF)+cells(0xc3000010|MOVED,0,32*G)}), 2
    yield "consistent second reg", record(bad={"reg": cells(BDF)+cells(0xc3000010|BDF,0,32*G)}), 0

    # Optional BAR2, adjacent and overlapping intervals, and 64-bit edge values.
    bar2 = cells(0xc3030018,96*G,2*M)
    yield "adjacent BAR2", record(extra=bar2), 0, "BAR2 base=0x0000001800000000 last=0x00000018001fffff bytes=2097152 tag=0xc3030018"
    yield "duplicate BAR2", record(extra=bar2*2), 2
    yield "BAR2 overlaps BAR0", record(extra=cells(0xc3030018,96*G-2*M,2*M)), 2
    yield "BAR2 overlaps BAR5", record(extra=cells(0xc3030018,0xe0000000,2*M)), 2
    yield "BAR5 overlaps BAR0", record(base5=96*G-M), 2
    yield "BAR2 stale BDF", record(extra=cells(0xc3000018|MOVED,96*G,2*M)), 2
    yield "BAR2 non-power size", record(extra=cells(0xc3030018,96*G,3*M)), 2
    yield "BAR2 I/O space", record(extra=cells(0x81030018,0x4000,0x100)), 2
    yield "BAR0 upper cell assigned", record(extra=cells(0x82030014,0xe1000000,M)), 2
    yield "BAR4 memory overlaps BAR0", record(extra=cells(0x83030020,64*G,M)), 2
    yield "BAR4 I/O valid", record(extra=cells(0x81030020,0x4000,0x100)), 0
    yield "BAR0 end U64", record(base=(1<<64)-32*G), 0, "BAR0 base=0xfffffff800000000 last=0xffffffffffffffff bytes=34359738368 tag=0xc3030010"
    yield "size high bit", record(base=1<<63,width=1<<63), 1, "BAR0 base=0x8000000000000000 last=0xffffffffffffffff bytes=9223372036854775808 tag=0xc3030010"
    yield "moved bdf formatting", record(bdf=MOVED), 0, "pci=1002:744c revision=c8 subsystem=1eae:7901 class=030000 bdf=57:11.0"
    yield "non-exact fit", record(width=64*G), 1, "BAR0_exact_32GiB=no discovery_offsets=fit BAR5_status_offsets=fit"
    yield "BAR5 short fit", record(size5=256*1024), 1, "BAR0_exact_32GiB=yes discovery_offsets=fit BAR5_status_offsets=outside"
    yield "small BAR0", record(width=256*M), 1, "BAR0_exact_32GiB=no discovery_offsets=outside BAR5_status_offsets=fit"
    hints = {"AAPL,boot-display": bytes.fromhex("deadc0de"), "iommu-parent": bytes.fromhex("f00dd00d")}
    yield "presence only", record(bad=hints), 0, "AAPL,boot-display=present iommu-parent=present (property presence only)"
    yield "unrelated properties", nv+'  | "ignored" = "synthetic-marker"\n'+target, 0
    yield "invalid data redacted", record(omit="reg")+'  | "reg" = "synthetic-marker"\n', 2
    yield "duplicate hint redacted", record(bad=hints)+'  | "iommu-parent" = "synthetic-marker"\n', 2


def check_output(result, expected, extra):
    lines = result.stdout.splitlines()
    if result.returncode != expected:
        return f"expected {expected}, got {result.returncode}"
    if result.stderr or re.search("deadc0de|f00dd00d|synthetic-marker", result.stdout, re.I):
        return "unexpected stderr or fixture marker"
    if not lines or lines[0] != "source=stdin (unverified input)":
        return "missing input disclaimer"
    if expected == 2:
        if len(lines) != 2 or not re.fullmatch(r"result=inconclusive reason=[A-Za-z0-9_,.-]+", lines[1]):
            return "malformed rejection"
    else:
        if lines[-1] != ("result=published-32GiB" if not expected else "result=outside-trial-criteria"):
            return "unexpected result"
        if "scope=published-ranges-only decode=unknown discovery_read=untested DMA=untested" not in lines:
            return "missing scope disclaimer"
        if expected == 0 and "BAR0_exact_32GiB=yes discovery_offsets=fit BAR5_status_offsets=fit" not in lines:
            return "unexpected size/decode summary"
        if any(s not in lines for s in extra):
            return "missing expected output line"


if __name__ == "__main__":
    if not SCRIPT.is_file():
        raise SystemExit("Missing xtx-bar32.pl")
    env = dict(PATH="/usr/bin:/bin", LANG="C", TMPDIR=str(HERE), TEMP=str(HERE), TMP=str(HERE))
    totals = [0, 0, 0]
    failed = 0
    for label, tree, expected, *extra in cases():
        result = subprocess.run(["/usr/bin/perl", str(SCRIPT), "--stdin"], input=tree,
                                cwd=HERE, env=env, capture_output=True, text=True, timeout=5)
        totals[expected] += 1
        error = check_output(result, expected, extra)
        if error:
            failed += 1
            print(label, error)
    print("Synthetic exit groups 0/1/2", totals, "mismatches", failed)
    raise SystemExit(bool(failed))
