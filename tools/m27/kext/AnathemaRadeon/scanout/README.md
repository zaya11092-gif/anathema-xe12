<!-- SPDX-License-Identifier: MIT -->
# Desktop Radeon scanout planning

Run `bash tests/run_scanout.sh` from AnathemaRadeon. The executable tests use
the P0 C parser, the project AnaScanoutFrame definition and synthetic memory.
The IOKit stand-in supplies IOReturn. Minimal host headers also let the
display guard run with standard C functions and 4 KiB page rounding.

Call `AnaSDMA::discover` with the PCI pair, the discovery blob from that
same function and caller-owned scratch storage. The two currently modeled
combinations are 1002:744c with GC 11.0 / SDMA 6.0 and 1002:13c0 with
GC 10.3 / SDMA 5.2. These are test inputs. Real IP revisions need verification.
Unknown or ambiguous results prevent packet generation.

Pass that result to `planMapped` with a linear BGRA/BGRX frame and an
immutable mapping snapshot. Capacity and return value are in 32-bit words.
Zero means no plan. The mapping owner supplies unique adapter and backing
identities, a VM generation, pinned GPU virtual spans in descriptor order,
and an independent destination. The owner must handle alias tracking,
cache coherency and synchronization until completion. Never derive GPU VAs
from a CPU pointer or the PCI aperture.

After validating all mappings, the planner combines adjacent GPU virtual
addresses into runs before splitting at the 4 MiB packet limit. A gap ends
a run. Physical adjacency is irrelevant. Row padding stays untouched.

The host suite replays synthetic 610M and 7900 XTX discovery records on
separate address spaces. It checks packet addresses, pixel bytes, sentinels
and rejection of stale or cross-adapter bindings. For a tightly packed
1024 × 768 frame backed by 768 consecutive 4 KiB mappings, one packet now
covers all 3 MiB. A caller already passing a single span sees no change.

The [Radeon PCI layer](../lkpi/lx_pci.c) currently attaches one adapter at a
time. The [user library](../user/andrm_iokit.c) asks for one matching service.
[The host test](../tests/andrm_test.c) supplies two mock connections to check
which adapter each descriptor reports. Two opens can refer to the same card.
Passing both synthetic profiles leaves simultaneous operation untested.

This code registers no framebuffer and submits no packets. Firmware, queues,
residency management and a real display backend remain separate work.

Adapted from the [MIT scanout tests](https://github.com/Jason-V-hub/anathema-drivers/tree/63aea5006b4290a74c416c1a866bffb6582a45a4/tests/gpu)
and their original packet format references. The repository MIT license applies.

When discovery and mapping come from separate snapshots, use
`planDiscovered` in `discovered_copy.h`. Stamp the bytes with the boot,
adapter cookie, reset epoch and PCI IDs at capture. Supply the current
provider independently. Its cookie must also match the active VM, even
when the other card has the same PCI IDs. Keep cookies unique, advance
the epoch on reset and invalidate old mappings before reuse. The caller
must serialize changes throughout planning and use. This checks consistency
of supplied records only. It cannot prove who captured the bytes.

For an offline indirect buffer, `planDiscoveredIB` in `discovered_ib.h`
uses the same inputs plus a separate GPU-readable binding in the current
VM. Supply the GPU mapping and start and length alignments in bytes.
This helper accepts power-of-two alignments of at least four bytes.
Capacity is in 32-bit words. The return value is in **bytes**, including
any trailing zero SDMA NOPs. Zero means no plan and leaves the output
unchanged. Keep all three mappings pinned through completion.

Before choosing command storage, `measureDiscoveredIB` accepts the same
discovery, VM, source and target plus the required size alignment. It
counts exact padded **bytes** without an output buffer. Zero indicates
invalid input or an oversized command. For a padded 4K target, changing
source runs from 15 to 16 pages can increase the size from 60,480 to
73,728 bytes because more breaks fall inside rows. Rerun the full planner
with the actual IB binding and current inputs before using any result.
After a remap, different commands can have the same padded size. Use only
the nonzero byte count from the fresh plan. A shorter plan can leave old
commands beyond that length.

The same 16-page example fits a 64 KiB command buffer in two parts.
The first 1,920 rows take 65,536 bytes and the last 240 take 8,224 bytes.
Padding each part separately brings the total to 73,760 bytes, 32 more
than the unsplit command. Pass the original frame, head and mappings
to `measureDiscoveredRows` and `planDiscoveredRows` with `CopyRows{0,1920}`
then `CopyRows{1920,240}`. The fields are the zero-based first row and
the number of complete rows. Both helpers return padded **bytes**.
The output capacity for `planDiscoveredRows` is in **32-bit words**.
Each call checks the original picture and all declared mapping extents
before advancing by the source stride and destination pitch.
A manually cropped head loses the original prefix.

The limit applies to each command. A valid row range can fit even if
the entire picture needs more than one command. Keep each command
unchanged until its consumer has finished with it. The caller still owns
the snapshot, reserves the entire destination until completion and
discards a partial picture if any part fails or its mappings change.

The host tests compare both profiles with the raw plans, including
short buffers and padding. No allocation, queue or device is opened.

The display guard checks all eight memory-hub addresses before sampling
them. A missing register read, an invalid location pair or a changed BAR5
owner stops setup. The mapping remains single-owner. This does not enable
two GPUs to share a guard.

For optional register layout tests, set ASIC_REG to the
[AMD asic_reg directory in Linux v6.12](https://github.com/torvalds/linux/tree/v6.12/drivers/gpu/drm/amd/include/asic_reg)
and run `bash tests/run_desktop_regs.sh`. Only AMD's MIT DCN offset and mask
headers and MMHUB offset headers are used. The checks cover DCN 2.1.0 with MMHUB
1.0, DCN 3.1.4 through 3.1.6 with MMHUB 2.3.0 and DCN 3.2.0 with MMHUB
3.0.0. These are layout comparisons only.
They cannot select the correct revision or establish a safe live display
route. No register headers are redistributed here.

## APU console and plane comparison

A successful VRAM reservation can cover two different pictures. For a
single linear 32-bit ARGB8888 plane, `matchApuConsole` in `apu_console.h`
compares the CPU console and the decoded pipe in VRAM-relative bytes.
The host test includes a synthetic 1024 × 768 integrated display with
padded rows and a separate prefix before the first pixel.

Use `xb_boot_console` for one observation of the reservation, first-pixel
offset, width, height, row bytes and depth. The legacy `xb_boot_fb`
returns the same reservation without the separate offset. Two pictures
can have the same span and different offsets, so never infer the offset
by subtracting picture length from the span. Use the full-width values
from the snapshot. The legacy call narrows dimensions to 32 bits, which
can hide a difference in width or depth. The helper
requires separate nonzero CPU ranges for the APU carve-out and BAR0.
Exactly one pipe must be enabled and unblanked. All others must be
disabled and blanked. A refusal clears the result.

As in `AnathemaFB/adisp.cpp`, compare the console stride with the decoded
pitch rounded down to a whole group of 64 pixels. Some firmware writes
the pixel count directly. For a 1920-pixel row, both 0x77f and 0x780
then give 7680 bytes. The guard still reserves the full decoded span
and checks the original pitch when comparing samples.

This checks geometry only. Verify the adapter, timing selection, complete
display route, uncompressed layout, viewport origin and in-use surface
independently. The helper performs no device access, allocation or copy.

For a stronger host comparison, `matchApuPrimary` in `apu_primary.h`
takes the same inputs plus both controls on all four pipes and the
named pipe’s surface words. Mark only successfully observed words as
present. A missing or all-ones word refuses the whole comparison.

The sole unblanked pipe must select its own running timing generator.
The check requires a linear, unrotated, unmirrored primary at origin
zero with compression and cursor disabled. The requested VMID must be
zero, no flip may be pending and the earliest in-use address must match
the requested address. Read both INUSE words. Two zeros mean the current
address was not reported, as on one Cezanne firmware screen before any
flip. Otherwise the current address must also agree. DCN 2.1.0 defines
no VMID fields in the two in-use high words. The comparison still
refuses a nonzero top nibble.

The decoded picture must match the guard and console. This comparison
alone cannot establish which picture is on screen. Verify the adapter,
revision, complete unscaled route and stability separately.

## XTX boot framebuffer handoff

Use `planBootCopy` only after discovery and independent confirmation of the
active linear surface. Record the GOP address and BAR0 together before PCI
reconfiguration. Resolve the firmware display path to a unique adapter
cookie and keep the cookie stable through relocation. An absent GOP,
ambiguous path, modeset or reset invalidates the snapshot. Never substitute
the virtual VGA framebuffer or infer the owner from an address alone.

Pass the independently verified, page-aligned VRAM size in bytes after the
current aperture in `bootHead` and `planBootCopy`. The surface and its entire
pinned reservation must fit both the aperture and VRAM. A 32 GiB BAR alone
does not make 32 GiB accessible. The original overloads reject windows larger
than 256 MiB. Use the explicit limit even for smaller windows when known.

`BootSurface` uses byte counts, including pitch. `PinnedSurface.offset` is the
start of an exclusive VRAM reservation relative to VRAM zero. Its GPU mapping
must start at that same offset and stay pinned through completion. The planner
checks the full framebuffer against both BAR windows and the reservation.
It preserves the offset when PCI moves BAR0 and emits copies into the
independently bound GPU virtual mapping. Return value is a dword count.
Zero leaves the packet buffer untouched. No ring or doorbell is accessed.

The test uses the two BAR0 addresses observed in a Q35 passthrough boot
and a synthetic padded surface. It interprets the emitted copies in host
memory to check pixel contents and untouched padding. It does not establish
an active physical display or GPU fence completion.

### Offscreen discovery replay for the 610M and XTX

Run `bash tests/run_scanout.sh` from AnathemaRadeon. With no arguments the
script checks synthetic records only. Each reference fixture must pass under
its own profile and fail under the other. The script also checks the exact
refusal messages for four primary row problems on both profiles.

To also check one locally supplied discovery table, select the known adapter
with `--610m-stdin` (1002:13c0) or `--xtx-stdin` (1002:744c). The script
accepts up to 10 KiB of binary input and labels the supplied record.
Look for `Supplied record passed CPU replay` to distinguish its result
from those of the fixtures. No selector identifies the physical device.
Keep raw tables private.

Unknown or extra arguments and empty, unreadable or oversized input return
status 2. A rejected record returns 1. When P0 retained records, the
diagnostic lists the table version, die count and the first GC and SDMA
versions reported for die zero, instance zero. These are the primary rows.
The replay flags a missing primary row, duplicates, harvest marks and
missing base entries. It checks every retained primary row, so a second
row can explain a refusal even when the first version matches. A row on
another die or instance cannot supply the primary version. The [P0 parser](../probe/radeon_probe.c)
applies a separate harvest table entry to the matching block and instance
on every die.

The test plans linear BGRA transfers at 1024×768, 1280×800 and 3840×2160 using
fictional GPU virtual mappings. It checks each packet and the total byte
range on the CPU. It requires no GOP or monitor. A pass establishes
compatibility with the planner only. Hardware execution still requires
real pinned mappings, a working queue, a completion fence and independent
readback of the destination.
