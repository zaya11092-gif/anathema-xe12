# SPDX-License-Identifier: MIT
"""Synthetic IORegistry → Perl output parity and offline BAR0 comparisons."""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
registry = runpy.run_path(str(HERE / "test_bar32.py"))
fixture = runpy.run_path(str(HERE / "test_crosscheck.py"))
cells, record = registry["cells"], registry["record"]
MIB, GIB = registry["M"], registry["G"]
EFI, OS, WIDTH = 0xe800000000, 0x1000000000, 32 * GIB
BAR2, SIZE2, BAR5 = 0x1800000000, 256 * MIB, 0xdd200000
HOPS = ", ".join(f"({bdf}, e800000000, f00fffffff)"
                 for bdf in ("(2, 0, 0)", "(1, 0, 0)", "(0, 1, 1)"))
CONFIG = "XTX config command=0x6 memory_decode=true BAR2=0xf000000000 BAR5=0xdd200000\n"
BOOT = (
    fixture["HEADER"] + fixture["PREFLIGHT"].replace(fixture["HOPS"], HOPS)
    + CONFIG + fixture["PRESERVED"] + fixture["FINAL"] + fixture["FOOTER"]
).replace("0x1000000000", f"{EFI:#x}")


def tree(base=OS, width=WIDTH, bar2=BAR2, space=0xc2):
    # I/O BAR4 and the ROM assignment do not belong in the memory BAR list.
    extra = cells(0x81030020, 0x1000, 256) + cells(0x82030030, 0xdd300000, 128 * MIB)
    if bar2 is not None:
        extra += cells((space << 24) | 0x030018, bar2, SIZE2)
    return record(base=base, width=width, base5=BAR5, tag0=space, extra=extra,
                  bad={"iommu-parent": b"synthetic"}, braces=True)


def synthetic_report(base=OS, width=WIDTH, bar2=BAR2, space=0xc2):
    # Build the macOS-format test fixture independently. Never promote --stdin
    # output to trusted evidence or pass any live IORegistry data to this test.
    sample = fixture["report"](base=base, width=width, include2=False)
    sample = sample.replace("tag=0xc3030010", f"tag=0x{space:02x}030010")
    sample = sample.replace("00000000e0000000", f"{BAR5:016x}")
    sample = sample.replace("00000000e00fffff", f"{BAR5+MIB-1:016x}")
    if bar2 is not None:
        row = (f"BAR2 base=0x{bar2:016x} last=0x{bar2+SIZE2-1:016x} "
               f"bytes={SIZE2} tag=0x{space:02x}030018")
        sample = sample.replace("BAR2=unreported", row)
    return sample


def collect(options, label, data, expected, reason=None):
    raw = subprocess.run(["/usr/bin/perl", HERE / "xtx-bar32.pl", "--stdin"],
                         input=tree(**data), **options)
    payload = (["result=inconclusive reason=" + reason] if reason else
               synthetic_report(**data).splitlines()[1:])
    if (raw.returncode != expected or raw.stderr or
            raw.stdout.splitlines() != ["source=stdin (unverified input)", *payload]):
        raise SystemExit(f"{label}: collector status, provenance or payload mismatch")
    return raw.stdout


def check(options, label, text, strict, placement=None, base=OS, width=WIDTH):
    folder = Path(options["cwd"])
    report = folder / "synthetic-registry.txt"
    report.write_text(text, encoding="ascii")
    command = [sys.executable, "-IB", HERE / "crosscheck.py"]
    for args in ([], ["--report"]):
        actual = subprocess.run([*command, *args, folder / "synthetic-loader.txt", report],
                                **options)
        status = strict
        expected = {"hardware_access=none", "same_boot=unverified", "forwarding=untested"}
        if args and placement:
            status = 0 if width == WIDTH else 1
            expected.update(("result=ASSIGNMENT_OK" if not status else "result=REJECT",
                             "size_32gib=PASS" if not status else "size_32gib=FAIL",
                             "placement=" + placement, "strict=" + ("REJECT" if strict else "OK"),
                             f"efi_base={EFI:#x}", f"os_base={base:#x}",
                             f"efi_bytes={WIDTH}", f"os_bytes={width}", "samples=1",
                             "bar2=unreported" if "BAR2=unreported" in text.splitlines()
                             else "bar2=reported"))
        else:
            expected.add("result=" + ("OK", "REJECT", "UNCERTAIN")[status])
            if args and status == 2:
                expected.update(("size_32gib=UNKNOWN", "placement=UNKNOWN"))
        # Require one unambiguous value for each asserted field.
        keys = {field.split("=")[0] for field in expected}
        fields = [field for field in actual.stdout.split() if field.split("=")[0] in keys]
        if (actual.returncode != status or actual.stderr or sorted(expected) != sorted(fields)):
            raise SystemExit(f"{label} ({'report' if args else 'strict'}): "
                             f"expected exit {status} {sorted(expected)}, "
                             f"got {actual.returncode} {actual.stdout!r}")


def main():
    # The two boot stages may differ. All ranges within one assignment must
    # remain disjoint, including the final 256 MiB of BAR0.
    cases = [
        ("relocated, adjacent BAR2", {}, 0, "MOVED"),
        ("same, adjacent BAR2", dict(base=EFI, bar2=EFI+WIDTH), 0, "SAME"),
        ("relocated, BAR2 absent", dict(bar2=None), 0, "MOVED"),
        ("relocated, memory space 3", dict(space=0xc3), 0, "MOVED"),
        ("same, 256 MiB", dict(base=EFI, width=SIZE2, bar2=EFI+WIDTH), 1, "SAME"),
        ("relocated, 256 MiB", dict(width=SIZE2), 1, "MOVED"),
        ("relocated, 64 GiB", dict(width=64*GIB, bar2=128*GIB), 1, "MOVED"),
        ("overlapping BAR2", dict(bar2=BAR2-SIZE2), 2, None),
    ]
    with tempfile.TemporaryDirectory(prefix="synthetic-chain-", dir=HERE) as tmp:
        options = dict(cwd=tmp, capture_output=True, text=True, timeout=5,
                       env=dict(LC_ALL="C", TMPDIR=tmp, TMP=tmp, TEMP=tmp))
        (Path(tmp) / "synthetic-loader.txt").write_text(BOOT, encoding="ascii")
        for label, data, code, placement in cases:
            raw = collect(options, label, data, code, "overlapping-ranges" if code == 2 else None)
            check(options, label + " via stdin", raw, 2)
            strict = 1 if placement == "MOVED" else code
            check(options, label, synthetic_report(**data), strict, placement,
                  data.get("base", OS), data.get("width", WIDTH))

        # A syntactically valid date is not a boot identifier. Reject mixed
        # captures in both orders even when either report would pass alone.
        moved = synthetic_report()
        same = synthetic_report(base=EFI, bar2=EFI+WIDTH).replace("12:34:56", "12:34:55")
        invalid = [
            ("missing timestamp", moved.replace(fixture["SOURCE"], "source=macOS-IORegistry")),
            ("wrong weekday", moved.replace("Tue Dec", "Mon Dec")),
            ("stale same then moved", same + moved),
            ("stale moved then same", moved + same),
            ("truncated retry", moved + same.splitlines(keepends=True)[0]),
        ]
        for label, text in invalid:
            check(options, label, text, 2)
    comparisons = 2 * (2 * len(cases) + len(invalid))
    print(f"Passed {len(cases)} synthetic Perl cases and {comparisons} strict/report CLI comparisons")


if __name__ == "__main__":
    main()
