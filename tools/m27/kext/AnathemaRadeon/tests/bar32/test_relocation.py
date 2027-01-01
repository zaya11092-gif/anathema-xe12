# SPDX-License-Identifier: MIT
"""Synthetic CLI regressions for strict equality and independent BAR0 reporting."""
from collections import Counter
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
fixture = runpy.run_path(str(HERE / "test_crosscheck.py"))
report, change = fixture["report"], fixture["change"]
MIB, GIB, WIDTH = fixture["MIB"], fixture["GIB"], fixture["WIDTH"]
EFI, OS = 0xe800000000, 0x1000000000
LOG = fixture["BOOT"].replace("1000000000", "e800000000").replace("17ffffffff", "efffffffff")
PRE, KEEP, FINAL = LOG.splitlines(keepends=True)[1:4]
CONFIG = "XTX config command=0x6 memory_decode=true BAR2=0xf000000000 BAR5=0xdd200000\n"
V2 = change(LOG, KEEP, CONFIG + KEEP)
STOP = "BAR32 STOP: synthetic-private-marker\n"
SCOPE = "scope=offline-records hardware_access=none same_boot=unverified forwarding=untested"


def later(text):
    return change(text, "12:34:56", "12:34:57")


def move_bar(text, number, start):
    """Change only the specified assignment, preserving its length and tag."""
    row, = (line for line in text.splitlines() if line.startswith(f"BAR{number} base="))
    item, _, _, size, tag = row.split()
    end = start + int(size.split("=")[1]) - 1
    return change(text, row, f"{item} base=0x{start:016x} last=0x{end:016x} {size} {tag}")


def invalid_cases():
    mac = report()
    # A base mismatch would hide these failures if strict rejection alone were reclassified.
    yield "preservation conflict", change(LOG, KEEP, fixture["PRESERVED"]), mac, 1, "base-mismatch"
    yield "missing preservation", change(LOG, KEEP, ""), mac, 2, "missing-duplicate-or-out-of-order"
    yield "missing final", change(LOG, FINAL, ""), mac, 2, "missing-duplicate-or-out-of-order"
    yield "wrong code", change(LOG, "code=15", "code=8"), mac, 1, "wrong-rebar-size-or-code"
    yield "conflicting EFI width", change(LOG, "32768 MiB", "256 MiB"), mac, 1, "width-mismatch"
    yield "wrong slot", LOG, report(slot=1), 1, "bdf-mismatch"
    yield "stale BAR0 tag", LOG, change(mac, "c3030010", "c3040010"), 2, "inconsistent-bar-tag"
    yield "stale summary", LOG, change(mac, "32GiB=yes", "32GiB=no"), 2, "inconsistent-collector-summary"
    yield "short BAR5", LOG, report(size5=MIB//4), 1, "short-bar5"
    yield "OS-only windows", change(LOG, PRE, fixture["PREFLIGHT"].replace(
        "base=0x1000000000", "base=0xe800000000")), mac, 1, "reported-window-too-small"
    yield "second parent short", change(LOG, "efffffffff)]", "efffefffff)]"), mac, 1, "reported-window-too-small"
    yield "opaque route", LOG.replace("((2, 0, 0)", "..."), mac, 2, "unreadable-bridge-list"
    yield "repeated parent", LOG.replace("((0, 1, 0)", "((2, 1, 0)"), mac, 1, "invalid-bridge-order"
    yield "upper bound", LOG.replace("efffffffff", "effffffffe"), mac, 2, "invalid-bridge-endpoints"
    for title, text in (("prior STOP", STOP+LOG), ("later STOP", V2+STOP),
                        ("late rollback", V2+"rollback\n"), ("bad retry", LOG+PRE+STOP)):
        yield title, text, mac, 1, "loader-stop-or-failure"
    yield "STOP still wins", LOG+STOP, "", 1, "loader-stop-or-failure"
    for title, text in (("retry", LOG+PRE), ("two attempts", LOG+fixture["BOOT"]),
                        ("partial capture", LOG[:-4])):
        yield title, text, mac, 2, "not-one-final-boot-log"
    yield "missing EFI", None, mac, 2, "unreadable-input"
    yield "missing OS", LOG, None, 2, "unreadable-input"
    yield "empty OS", LOG, "", 2, "empty-or-oversize"
    yield "missing BAR0", LOG, change(mac, mac.splitlines()[2]+"\n", ""), 2, "incomplete-or-duplicate-collector"
    yield "missing BAR5", LOG, change(mac, mac.splitlines()[4]+"\n", ""), 2, "incomplete-or-duplicate-collector"
    yield "source removed", LOG, change(mac, fixture["SOURCE"], ""), 2, "incomplete-or-duplicate-collector"
    yield "incomplete OS", LOG, mac[:-8], 2, "inconsistent-collector-summary"
    yield "repeated OS", LOG, mac+later(mac), 2, "incomplete-or-duplicate-collector"
    # Simultaneous memory resources must be disjoint even when BAR0 itself is valid.
    for title, text in (
        ("BAR2 aliases first byte", move_bar(mac, 2, OS)),
        ("BAR2 occupies tail", move_bar(mac, 2, OS+WIDTH-2*MIB)),
        ("BAR5 inside BAR0", move_bar(mac, 5, OS+MIB)),
        ("BAR4 aliases BAR2", move_bar(report(include4=True), 4, 192*GIB)),
        ("BAR4 aliases BAR5", move_bar(report(include4=True), 4, 0xe0000000)),
        ("BAR5 inside BAR2", move_bar(mac, 5, 192*GIB+MIB)),
    ):
        yield title, LOG, text, 2, "overlapping-bar-ranges"
    yield "wrong last byte", LOG, change(mac, "17ffffffff", "1800000000"), 2, "inconsistent-bar-range"
    for title, key, replacement in (("early config", PRE, CONFIG+PRE), ("late config", FINAL, FINAL+CONFIG)):
        yield title, change(LOG, key, replacement), mac, 2, "misplaced-xtx-config"
    for title, config, reason in (
        ("duplicate metadata", CONFIG*2, "ambiguous-xtx-config"),
        ("truncated metadata", CONFIG[:-6]+"?\n", "incomplete-xtx-config"),
        ("metadata conflict", CONFIG.replace("true", "false"), "inconsistent-xtx-config"),
        ("EFI BAR2 inside", CONFIG.replace("f000000000", "eff0000000"), "overlapping-efi-bases"),
        ("EFI BAR5 inside", CONFIG.replace("dd200000", "e800000000"), "overlapping-efi-bases"),
        ("EFI extra BARs alias", CONFIG.replace("f000000000", "dd200000"), "overlapping-efi-bases"),
    ):
        yield title, change(V2, CONFIG, config), mac, 2, reason


def repeat_cases():
    mac = report()
    yield "duplicate", mac, "repeat-not-later"
    yield "backwards", change(mac, "12:34:56", "12:34:55"), "repeat-not-later"
    yield "previous day", change(later(mac), "Tue Dec 29", "Mon Dec 28"), "repeat-not-later"
    yield "stale short BAR5", change(report(size5=MIB//4), "12:34:56", "12:34:55"), "repeat-not-later"
    yield "missing repeat", None, "unreadable-input"
    yield "empty repeat", "", "empty-or-oversize"
    yield "truncated repeat", later(mac)[:-5], "inconsistent-collector-summary"
    yield "unverified repeat", change(mac, fixture["SOURCE"], "source=stdin (unverified input)"), "unverified-collector-source"
    yield "repeat overlap", later(move_bar(mac, 2, OS)), "overlapping-bar-ranges"
    for title, text in (
        ("new BDF", report(bus=4)), ("new placement", report(base=EFI)),
        ("new width", report(width=16*GIB)), ("BAR2 moved", move_bar(mac, 2, OS+WIDTH)),
        ("BAR2 missing", report(include2=False)), ("BAR4 appeared", report(include4=True)),
        ("BAR5 moved", move_bar(mac, 5, 0xdd200000)), ("BAR5 size", report(size5=2*MIB)),
        ("BAR5 short", report(size5=MIB//4)),
        ("BAR0 space changed", change(mac, "c3030010", "c2030010")),
    ):
        yield title, later(text), "conflicting-os-samples"


def xboot_cases(check):
    # Selected lines in saved order. The final framebuffer precedes the
    # initial inventory. Neither establishes which GPU owns the screen.
    # The off setting is an independent choice in this example.
    before = (fixture["HEADER"] +
              "framebuffer: 1920x1080 stride 2048 at 0xc00000000 (passed to kernel)\n"
              "rebar: off (anxrebar=0), display cards left as the firmware set them\n")
    after = ("screens: 2 graphics output(s)\n"
             "screen 1: the console's own (no device path) 1024x768 stride 1024 BltOnly no memory\n"
             "screen 2: Pci(5,0)/Pci(3,0) 1024x768 stride 1024 Bgr memory 0xc00000000+0x300000 <- macOS\n"
             "gop: modes 1024x768/Bgr 1920x1080/Bgr\n"
             "gop: screen's own size Some((1920, 1080)), firmware's mode 1024x768\n"
             "gop: switched to 1920x1080: set_mode Ok(())\n" + fixture["FOOTER"])
    # Same four records as anathema-xboot's matches_driver_records test.
    pre = fixture["PREFLIGHT"]
    config = "XTX config command=0x6 memory_decode=true BAR2=0x1800000000 BAR5=0xdd200000\n"
    good = pre + config + fixture["PRESERVED"] + fixture["FINAL"]
    inputs = [before + good + after, report()]
    check("xboot strict", inputs, 0, "result=OK bdf=03:00.0 base=0x1000000000 bytes=34359738368 code=15", True)
    check("xboot", inputs, 0,
          "result=ASSIGNMENT_OK size_32gib=PASS placement=SAME strict=OK bdf=03:00.0 "
          "efi_base=0x1000000000 os_base=0x1000000000 efi_bytes=34359738368 os_bytes=34359738368 "
          "samples=1 bar2=reported")

    # An explicit failure replaces the positive records. A missing result
    # alone cannot tell us whether xboot observed a change.
    for label, records, status, expected in (
        ("survey failed", "BAR32 failed before PCI survey: no upstream bridge evidence\n",
         1, "result=REJECT reason=loader-stop-or-failure"),
        ("changed", pre + "BAR32 failed: assignment, route or configuration changed\n",
         1, "result=REJECT reason=loader-stop-or-failure"),
        ("readback failed", pre + "BAR32 failed at readback: XTX memory decode unavailable\n",
         1, "result=REJECT reason=loader-stop-or-failure"),
        ("no readback", pre, 2, "result=UNCERTAIN reason=missing-duplicate-or-out-of-order"),
    ):
        inputs = [before + records + after, report()]
        check(label + " strict", inputs, status, expected, True)
        check(label, inputs, status, expected + " size_32gib=UNKNOWN placement=UNKNOWN")


def main():
    counts = Counter()
    failures = []
    with tempfile.TemporaryDirectory(prefix="synthetic-placement-", dir=HERE) as tmp:
        def check(label, inputs, status, expected, strict=False):
            args = [] if strict else ["--report"]
            for index, data in enumerate(inputs):
                path = Path(tmp) / ("missing" if data is None else f"synthetic-{index}")
                if data is not None:
                    path.write_bytes(data.encode("utf-8"))
                args.append(path)
            proc = subprocess.run([sys.executable, "-IB", HERE / "crosscheck.py", *args],
                                  cwd=tmp, env=dict(LC_ALL="C", TMPDIR=tmp, TMP=tmp, TEMP=tmp),
                                  text=True, capture_output=True, timeout=5)
            counts["strict" if strict else "report", status] += 1
            scope = SCOPE if strict else SCOPE + " freshness=unverified"
            if (proc.returncode != status or proc.stderr or
                    sorted(proc.stdout.split()) != sorted((scope+" "+expected).split())):
                failures.append((label, status, expected, proc.returncode, proc.stdout, proc.stderr))

        xboot_cases(check)
        for label, base, width, log, transform, samples in (
            ("same", EFI, WIDTH, LOG, None, 1),
            ("moved", OS, WIDTH, LOG, None, 1),
            ("same, stable", EFI, WIDTH, V2, None, 2),
            ("moved, stable", OS, WIDTH, V2, None, 2),
            ("decode off", OS, WIDTH, V2.replace("0x6 memory_decode=true", "0x4 memory_decode=false"), None, 1),
            ("unassigned extra bases", OS, WIDTH, change(V2, CONFIG, CONFIG.replace(
                "0xf000000000 BAR5=0xdd200000", "0x0 BAR5=0x0")), None, 1),
            ("last address", (1<<64)-WIDTH, WIDTH, LOG, None, 1),
            ("upward", EFI+WIDTH, WIDTH, V2, None, 1),
            ("reuse old base", OS, WIDTH, V2, lambda x: move_bar(x, 2, EFI), 1),
            ("adjacent below", OS, WIDTH, LOG, lambda x: move_bar(x, 2, OS-2*MIB), 1),
            ("adjacent above", OS, WIDTH, LOG, lambda x: move_bar(x, 2, OS+WIDTH), 1),
            ("old date, no nonce", OS, WIDTH, LOG,
             lambda x: change(x, "Tue Dec 29 12:34:56 2026", "Thu Jan  1 00:00:00 1970"), 1),
            ("same, narrow", EFI, 256*MIB, LOG, None, 1),
            ("moved, narrow", OS, 256*MIB, LOG, None, 1),
            ("moved, wider", OS, 64*GIB, LOG, None, 2),
        ):
            mac = report(base=base, width=width)
            if transform:
                mac = transform(mac)
            moved, wide = base != EFI, width == WIDTH
            strict_ok = not moved and wide
            strict_result = (f"result=OK bdf=03:00.0 base={EFI:#x} bytes={WIDTH} code=15" if strict_ok
                             else "result=REJECT reason=" + ("base-mismatch" if moved else "width-mismatch"))
            check(label+" strict", [log, mac], int(not strict_ok), strict_result, True)
            summary = ("result=ASSIGNMENT_OK size_32gib=PASS" if wide
                       else "result=REJECT reason=width-mismatch size_32gib=FAIL")
            expected = (f"{summary} placement={'MOVED' if moved else 'SAME'} "
                        f"strict={'OK' if strict_ok else 'REJECT'} bdf=03:00.0 "
                        f"efi_base={EFI:#x} os_base={base:#x} efi_bytes={WIDTH} os_bytes={width} "
                        f"samples={samples} bar2=reported")
            check(label, [log, mac]+([later(mac)] if samples == 2 else []), int(not wide), expected)

        for label, log, mac, status, reason in invalid_cases():
            verdict = "REJECT" if status == 1 else "UNCERTAIN"
            check(label, [log, mac], status,
                  f"result={verdict} reason={reason} size_32gib=UNKNOWN placement=UNKNOWN")
        for label, repeat, reason in repeat_cases():
            check(label, [V2, report(), repeat], 2,
                  f"result=UNCERTAIN reason={reason} size_32gib=UNKNOWN placement=UNKNOWN")
            if reason == "conflicting-os-samples":
                first = change(repeat, "12:34:57", "12:34:56")
                check(label+" reversed", [V2, first, later(report())], 2,
                      f"result=UNCERTAIN reason={reason} size_32gib=UNKNOWN placement=UNKNOWN")
        for label, first, reason in (("stable short BAR5", report(size5=MIB//4), "short-bar5"),
                                     ("stable other BDF", report(slot=1), "bdf-mismatch")):
            check(label, [V2, first, later(first)], 1,
                  f"result=REJECT reason={reason} size_32gib=UNKNOWN placement=UNKNOWN")
        # Missing optional BAR2 is explicit. A later date can have an earlier time of day.
        first = report(include2=False)
        second = change(first, "Tue Dec 29 12:34:56", "Wed Dec 30 00:00:01")
        check("overnight, no BAR2", [LOG, first, second], 0,
              "result=ASSIGNMENT_OK size_32gib=PASS placement=MOVED strict=REJECT "
              f"bdf=03:00.0 efi_base={EFI:#x} os_base={OS:#x} efi_bytes={WIDTH} os_bytes={WIDTH} "
              "samples=2 bar2=unreported")
    for failure in failures:
        print("Failed", *failure)
    print(f"Synthetic placement cases {sum(counts.values())}, failures {len(failures)}")
    for mode in ("strict", "report"):
        print(mode, "expected exits 0/1/2", [counts[mode, n] for n in range(3)])
    raise SystemExit(bool(failures))


if __name__ == "__main__":
    main()
