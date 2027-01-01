<!-- SPDX-License-Identifier: MIT -->
# RX 7900 XTX BAR0 relocation on X870

On 29 December 2026, Anathema retained a 32 GiB BAR0 on bare metal.
PCI enumeration moved the window. Comparing only base addresses would
have missed the successful allocation.

| Resource | Final EFI readback | Native Anathema | OS length |
| --- | --- | --- | --- |
| BAR0 | `0xe800000000` | `0x1000000000` | 32 GiB |
| BAR2 | `0xf000000000` | `0x1800000000` | 256 MiB |
| BAR5 | `0xdd200000` | `0xdd200000` | 1 MiB |

The ASUS TUF Gaming X870-PLUS WIFI system ran a Ryzen 9 9900X, Anathema
0.1.5 and macOS 27.3 build 26C62 with one logical CPU. The experiment
used a local BAR32 v2 loader and matching large-BAR changes to the PCI
stack. It did not test the stock loader. The 610M drove the desktop.
The RX 7900 XTX was PCI 1002:744c, revision c8, subsystem 1eae:7901.

Two registry snapshots 129 seconds apart agreed on the BAR0 length of
34,359,738,368 bytes in both assigned-addresses and IODeviceMemory.
All three parent bridge windows covered BAR0 and BAR2. The last byte
of BAR0 was `0x17ffffffff`. Starting at the next byte reaches BAR2 even
though both addresses fit the same bridge window.

The EFI log preceded kernel boot by ten seconds. Boot options, device
identity and the selected display matched. The records lack a shared
boot identifier. The new scripts below were tested with synthetic
records. The original native observation was checked independently
against the registry and EFI records.

## Reproduce the checks

From this directory on a host with 64-bit Perl and Python 3.9 or newer,
run the synthetic tests without accessing hardware.

```sh
perl ../xtx_boot.pl --test
for test in test_*.py; do python3 -IB "$test" || exit 1; done
```

On Anathema, `perl xtx-bar32.pl --macos` queries PCI registry properties
and prints a compact report for this board. Save the output locally.
The optional `--stdin` mode labels fixtures as unverified. The separate
`perl ../xtx_boot.pl` diagnostic only checks the narrower case where
the XTX owns a firmware framebuffer. It can report a different adapter
when the 610M drives the display. It cannot establish ownership of
a GPU mapping.

Compare the local v2 records or the opt-in [xboot BAR32 records](https://github.com/destinal/anathema/pull/15)
with a collector report from the same boot. Keep full logs private.

Logging observes the assignment and leaves the resize policy unchanged.
A reported change between the two loader samples is a rejection. A
missing readback alone is inconclusive. A successful record cannot show
which policy kept the BAR, which GPU drove the screen or whether DMA ran.

```sh
python3 -IB crosscheck.py --report BOOT_LOG REPORT [LATER_REPORT]
python3 -IB crosscheck.py BOOT_LOG REPORT
```

Report mode validates the EFI readback and printed parent windows, then
compares size and placement separately. A valid relocation can produce
`size_32gib=PASS placement=MOVED strict=REJECT`. The second command
requires identical bases. Both modes return 0 for success, 1 for rejection
and 2 for inconclusive evidence. The optional second report must be
later and agree on the memory assignments. Confirm boot identity and OS
bridge coverage independently.

## Remaining work

EFI memory decoding was enabled. OS decoding and CPU access to VRAM
remain unverified. Use the current OS assignment and an independently
verified VRAM bound before attempting a bounded discovery read. The
32 GiB aperture exceeds this card's 24 GiB of VRAM. No native SDMA job
ran on this boot and Metal reported zero devices.

[Original observations](https://github.com/Jason-V-hub/anathema/blob/c3004bfc5c072319868d0b2414eb9b99f0085a23/docs/x870/REBAR.md) · [MIT license](../../../LICENSE)
