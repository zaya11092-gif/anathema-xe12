#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare saved text records. Never invoke the loader or collector."""
from datetime import datetime
from typing import NamedTuple
import os
import re
import stat
import sys

GIB32 = 1 << 35
MAX64 = (1 << 64) - 1
HEADER = "anathema-xboot boot log"
FOOTER = "leaving boot services next"
FINAL = "BAR32 final readback OK before ExitBootServices"
BDF = r"([0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}\.[0-7])"
PCI = r"([0-9A-Fa-f]{4}:[0-9A-Fa-f]{4})"
ADDRESS = r"0x([0-9A-Fa-f]{1,16})"
PREFLIGHT = re.compile(
    rf"BAR32 preflight {BDF} {PCI} BAR0 base={ADDRESS} bytes=([0-9]{{1,20}}) "
    r"code=([0-9]{1,3}) bridges=\[([^\[\]\r\n]+)\]"
)
PRESERVED = re.compile(
    rf"rebar {BDF} {PCI}: BAR0 preserved ([0-9]{{1,20}}) MiB at {ADDRESS} \(BAR32\)"
)
CONFIG = re.compile(
    r"XTX config command=0x([0-9a-fA-F]{1,4}) memory_decode=(true|false) "
    rf"BAR2={ADDRESS} BAR5={ADDRESS}"
)
REBAR_LINE = re.compile(rf"rebar\s+{BDF}\s+{PCI}:\s*(.*)", re.I)
HOP = re.compile(
    r"\(\(([0-9a-f]{1,2}), ([0-9a-f]{1,2}), ([0-7])\), "
    r"([0-9a-f]{1,16}), ([0-9a-f]{1,16})\)"
)
FAILURE = re.compile(
    r"\bSTOP(?:PED)?\b|macOS was not started|No kernel started|anathema-xboot:\s*panic|"
    r"powering off \(ResetType::SHUTDOWN\)|going back to |\brollback\b|"
    r"^[ \t]*BAR32\b[^\n]*\b(?:failed|failure|aborted|error)\b", re.I | re.M
)
BAR = re.compile(
    r"BAR([0245]) base=0x([0-9a-f]{16}) last=0x([0-9a-f]{16}) "
    r"bytes=([0-9]{1,20}) tag=0x([0-9a-f]{8})"
)
SCOPE = "scope=published-ranges-only decode=unknown discovery_read=untested DMA=untested"


class Allocation(NamedTuple):
    bdf: str
    base: int
    width: int


class Sample(NamedTuple):
    when: datetime
    bar0: Allocation
    bars: tuple  # Canonical memory BAR rows, including tags and explicit absences.
    status_fits: bool

    def checked_bar0(self):
        require(self.status_fits, "short-bar5", 1)
        return self.bar0


class EvidenceError(Exception):
    """Only fixed reason codes are emitted. Never include filenames or input lines."""


def require(ok, reason, status=2):
    if not ok:
        raise EvidenceError(status, reason)


def read_saved(path, limit):
    # Refuse special files and links before opening. Refuse a changed file too.
    try:
        before = os.lstat(path)
        require(stat.S_ISREG(before.st_mode), "regular-file-required")
        require(0 < before.st_size <= limit, "empty-or-oversize")
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
        with os.fdopen(fd, "rb") as stream:
            current = os.fstat(fd)
            require(stat.S_ISREG(current.st_mode) and os.path.samestat(before, current),
                    "changed-input")
            data = stream.read(limit + 1)
            after = os.fstat(fd)
            require(len(data) == before.st_size == after.st_size and
                    before.st_mtime_ns == after.st_mtime_ns, "changed-input")
        text = data.decode("utf-8-sig").replace("\r\n", "\n")
    except (OSError, UnicodeError):
        raise EvidenceError(2, "unreadable-input") from None
    require("\x00" not in text and "\r" not in text, "invalid-text")
    return text


def bdf_tag(bdf):
    bus, dev, fn = re.split(r"[:.]", bdf)
    require(int(dev, 16) < 32, "invalid-slot")
    require(fn == "0", "wrong-function", 1)
    return (int(bus, 16) << 16) | (int(dev, 16) << 11)


def compare(first, second):
    for field in Allocation._fields:
        require(getattr(first, field) == getattr(second, field), field + "-mismatch", 1)


def check_hops(raw, target):
    # The guard formats Vec<((u8,u8,u8),u64,u64)> with Rust {:x?}.
    # These are printed ranges only. The first MCFG bus is not in the log.
    child = int(target.bdf[:2], 16)
    pos = 0
    while True:
        row = HOP.match(raw, pos)
        require(row, "unreadable-bridge-list")
        bus, slot, _, low, high = (int(token, 16) for token in row.groups())
        require(slot < 32 and bus < child, "invalid-bridge-order", 1)
        require(low % (1 << 20) == 0 and (high + 1) % (1 << 20) == 0,
                "invalid-bridge-endpoints")
        require(low <= target.base and high >= target.base + target.width - 1,
                "reported-window-too-small", 1)
        child, pos = bus, row.end()
        if pos == len(raw):
            return
        require(raw.startswith(", ", pos), "unreadable-bridge-list")
        pos += 2


def check_config(line, boot):
    # Optional v2 metadata lists bases only. It cannot establish BAR2/5 lengths.
    row = CONFIG.fullmatch(line)
    require(row, "incomplete-xtx-config")
    require(bool(int(row[1], 16) & 2) == (row[2] == "true"), "inconsistent-xtx-config")
    bar2, bar5 = int(row[3], 16), int(row[4], 16)
    require((not bar2 or bar2 != bar5) and
            all(not boot.base <= base < boot.base + boot.width for base in (bar2, bar5)),
            "overlapping-efi-bases")


def loader(text, *, reporting=False):
    # Early failures are appended to *previous* boot.log contents. Scan the
    # entire file before examining a seemingly complete block or its footer.
    require(not FAILURE.search(text), "loader-stop-or-failure", 1)
    lines = text.strip("\n").split("\n")
    require(lines[0] == HEADER and lines[-1] == FOOTER and
            lines.count(HEADER) == lines.count(FOOTER) == 1, "not-one-final-boot-log")
    events, other_cards, xtx_functions = [], set(), set()
    config = None
    for line in lines[1:-1]:
        if line.startswith("BAR32 preflight"):
            match = PREFLIGHT.fullmatch(line)
            require(match and match[6].strip(), "incomplete-preflight")
            events.append(("preflight", match))
        elif line == FINAL:
            events.append(("readback", None))
        elif (match := PRESERVED.fullmatch(line)):
            events.append(("preserved", match))
        elif reporting and re.match(r"^\s*xtx\s+config\b", line, re.I):
            require(config is None, "ambiguous-xtx-config")
            require(events and events[-1][0] in ("preflight", "preserved"), "misplaced-xtx-config")
            config = line
        elif line.strip().lower().startswith("rebar "):
            row = REBAR_LINE.fullmatch(line.strip())
            require(row, "unrecognized-rebar-line")
            bdf, pci, action = (part.lower() for part in row.groups())
            if pci == "1002:744c" and action.startswith("bar0"):
                require("preserv" not in action, "incomplete-preservation")
                raise EvidenceError(1, "other-xtx-bar0-action")
            if pci != "1002:744c":
                other_cards.add(bdf)
            else:
                require(re.match(r"bar[1-5]\b", action), "incomplete-rebar-record")
                xtx_functions.add(bdf)
        elif line.lstrip().lower().startswith(("bar32", "anathema-xboot", "rebar\t",
                                             "leaving boot services next")):
            raise EvidenceError(2, "unrecognized-loader-record")
    require([label for label, _ in events] == ["preflight", "preserved", "readback"],
            "missing-duplicate-or-out-of-order")
    pre, saved = events[0][1], events[1][1]
    require(pre[2].lower() == saved[2].lower() == "1002:744c", "wrong-pci-id", 1)
    first = Allocation(pre[1].lower(), int(pre[3], 16), int(pre[4]))
    second = Allocation(saved[1].lower(), int(saved[4], 16), int(saved[3]) << 20)
    compare(first, second)
    bdf_tag(first.bdf)
    require(first.bdf not in other_cards, "conflicting-pci-identity", 1)
    require(xtx_functions <= {first.bdf}, "multiple-xtx-functions", 1)
    require(int(pre[5]) == 15 and first.width == GIB32, "wrong-rebar-size-or-code", 1)
    require(first.base >= GIB32 and first.base % GIB32 == 0 and
            first.base + GIB32 <= MAX64, "invalid-loader-range", 1)
    if config is not None:
        check_config(config, first)
    return first, pre[6]


def parse_sample(text):
    lines = text.strip("\n").split("\n")
    require(len(lines) in (9, 10), "incomplete-or-duplicate-collector")
    stamp = re.fullmatch(r"source=macOS-IORegistry sampled_utc=(.+)", lines[0])
    require(stamp, "unverified-collector-source")
    try:
        sample = datetime.strptime(stamp[1], "%a %b %d %H:%M:%S %Y")
        require(stamp[1] == f"{sample:%a %b} {sample.day:2d} {sample:%H:%M:%S %Y}",
                "invalid-sample-time")
    except ValueError:
        raise EvidenceError(2, "invalid-sample-time") from None
    identity = re.fullmatch(
        rf"pci=1002:744c revision=c8 subsystem=1eae:7901 class=030000 bdf={BDF}", lines[1])
    require(identity, "missing-or-unexpected-board")
    bdf = identity[1].lower()
    tag_bdf = bdf_tag(bdf)
    intervals = {}
    which = (0, 2, 4, 5) if len(lines) == 10 else (0, 2, 5)
    for n, line in zip(which, lines[2:-4]):
        if n == 2 and line == "BAR2=unreported":
            continue
        field = BAR.fullmatch(line)
        require(field and int(field[1]) == n, "missing-or-unexpected-bar")
        start, last = int(field[2], 16), int(field[3], 16)
        size, tag = int(field[4]), int(field[5], 16)
        require((tag & 0x00ffffff) == (tag_bdf | (0x10 + 4*n)) and
                (tag & 0x1e000000) == 0x02000000, "inconsistent-bar-tag")
        require(start and size and not (size & (size - 1)) and start % size == 0 and
                last == start + size - 1, "inconsistent-bar-range")
        for low, high in intervals.values():
            require(last < low or high < start, "overlapping-bar-ranges")
        intervals[n] = start, last

    require(re.fullmatch(r"AAPL,boot-display=(?:present|absent) iommu-parent=(?:present|absent) "
                         r"\(property presence only\)", lines[-4]), "missing-property-summary")
    start, last = intervals[0]
    width = last - start + 1
    status_span = intervals[5][1] - intervals[5][0] + 1
    exact = width == GIB32
    discovery = width >= (24576 << 20) - 65536 + 10240
    status = status_span >= (0x16061 + 1) * 4
    summary = (f"BAR0_exact_32GiB={'yes' if exact else 'no'} "
               f"discovery_offsets={'fit' if discovery else 'outside'} "
               f"BAR5_status_offsets={'fit' if status else 'outside'}")
    result = "published-32GiB" if exact and status else "outside-trial-criteria"
    require(lines[-3:] == [summary, SCOPE, "result=" + result], "inconsistent-collector-summary")
    return Sample(sample, Allocation(bdf, start, width), tuple(lines[2:-4]), status)


def collector(text):
    return parse_sample(text).checked_bar0()


def report_assignment(boot, hops, reports):
    # Do not turn a strict base-mismatch exception into a pass. It may come
    # from *inside* the loader, and strict comparison precedes route checks.
    check_hops(hops, boot)
    sample = parse_sample(read_saved(reports[0], 16 << 10))
    if len(reports) == 2:
        repeat = parse_sample(read_saved(reports[1], 16 << 10))
        require(repeat.when > sample.when, "repeat-not-later")
        require(repeat.bar0 == sample.bar0 and repeat.bars == sample.bars,
                "conflicting-os-samples")

    os_view = sample.checked_bar0()
    require(boot.bdf == os_view.bdf, "bdf-mismatch", 1)
    same = boot.base == os_view.base
    wide = os_view.width == GIB32  # loader() already requires 32 GiB and code 15.
    print("result=ASSIGNMENT_OK" if wide else "result=REJECT reason=width-mismatch",
          "size_32gib=" + ("PASS" if wide else "FAIL"),
          "placement=" + ("SAME" if same else "MOVED"),
          "strict=" + ("OK" if boot == os_view else "REJECT"))
    print(f"bdf={boot.bdf} efi_base={boot.base:#x} os_base={os_view.base:#x}",
          f"efi_bytes={boot.width} os_bytes={os_view.width} samples={len(reports)}",
          "bar2=" + ("unreported" if "BAR2=unreported" in sample.bars else "reported"))
    return 0 if wide else 1


def main(args):
    reporting = args[:1] == ["--report"]
    if reporting:
        args = args[1:]
    counts = (2, 3) if reporting else (2,)
    if len(args) not in counts or any(x.startswith("-") for x in args):
        print("Usage: python3 -IB crosscheck.py BOOT_LOG COLLECTOR_REPORT")
        print("       python3 -IB crosscheck.py --report BOOT_LOG COLLECTOR_REPORT [LATER_REPORT]")
        return 0 if not reporting and args == ["--help"] else 64
    print("scope=offline-records hardware_access=none same_boot=unverified forwarding=untested")
    if reporting:
        print("freshness=unverified")
    try:
        boot, hops = loader(read_saved(args[0], 16 << 20), reporting=reporting)
        if reporting:
            return report_assignment(boot, hops, args[1:])
        os_view = collector(read_saved(args[1], 16 << 10))
        compare(boot, os_view)
        check_hops(hops, boot)
    except EvidenceError as exc:
        code, reason = exc.args
        print("result=" + ("REJECT" if code == 1 else "UNCERTAIN"), "reason=" + reason)
        if reporting:
            print("size_32gib=UNKNOWN placement=UNKNOWN")
        return code
    print(f"result=OK bdf={boot.bdf} base={boot.base:#x} bytes={boot.width} code=15")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
