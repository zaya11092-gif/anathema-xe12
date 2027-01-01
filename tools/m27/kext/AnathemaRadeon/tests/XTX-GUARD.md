<!-- SPDX-License-Identifier: MIT -->
# Navi 31 scanout and discovery checks

Run `bash tests/run_scanout.sh` in `AnathemaRadeon`. The only planner change
rejects inconsistent graphics and SDMA versions when a caller bypasses
`identify()`. The new display guard and identity model run in host tests only.

## Comparing the boot picture

The display reservation can stay the same when the first pixel moves.
`xtx_guard_matches_console` in [xtx_console.h](../scanout/xtx_console.h)
compares one linear ARGB8888 primary with a boot console in the current
BAR0. Set `memory.boot_fb` to the CPU address of the allocation and
`memory.boot_fb_bytes` to its size. Measure the offset from the start of
that allocation. Row bytes include padding on every row.

Both pictures must start at the same offset in VRAM and agree on width,
height and pitch. The check excludes active cursors and other running pipes.
It compares the full decoded pitch, without the APU helper's rounding to
groups of 64 pixels. Synthetic pitches of 1,985 and 2,000 pixels test
that distinction. Neither is a measurement of Navi 31 firmware.

Use one observation from one adapter. A BAR move requires fresh data.
Confirm ownership, routing, layout and settled primary addresses separately.
A match says nothing about training overlap, allocation or access to VRAM.

## Checks before relying on a result

* **Aperture.** With 24 GiB of VRAM, discovery starts at offset
  `0x5ffff0000`. The test exercises the actual P0 callback with a 10 KiB
  mock mapping. A 256 MiB BAR cannot reach it. A 32 GiB BAR covers the
  range, but its last 8 GiB are outside the modeled VRAM. Determine VRAM
  size independently and use the running OS assignment after relocation.
* **Identity.** A provider change or reset invalidates the mock sample.
  A production probe still needs a live provider locked against detach and
  reset. Require a matching boot, PCI function and reset epoch before and
  after discovery. Keep indexed writes disabled during passive discovery.
* **Display.** The synthetic DCN 3.2 and MMHUB 3.0 model separates CPU BAR
  addresses from GPU addresses. The plan reserves a prefix covering active
  surfaces, cursors and any in-window firmware framebuffer. With timing
  enabled, each unblanked pipe must select its own running timing generator.
  The guard rejects shared or crossed timing even if both generators run.
  This check alone cannot establish the full display route. A range match
  alone cannot identify the display owner. Verify ownership separately.
  Set `ASIC_REG` to AMD's `asic_reg` include directory to compare layouts
  against external register headers.
* **Primary surface.** The DCN 3.2 host sampler takes six additional
  words on each unblanked pipe with running timing. It refuses a pending
  flip, a nonzero primary or in-use VMID, or disagreement between the
  requested, earliest-in-use and in-use addresses. The size of an older
  picture is unknown. Even matching addresses can hide a change in size
  at the same location. VMID zero alone cannot establish direct VRAM
  addressing. These reads are non-atomic. The planner assumes a sampled
  state and does not repeat the checks on a hand-built one.
* **Training.** When long PSP memory training could overwrite the first
  32 MiB of VRAM, stop if the model reports overlap or any input is unknown.
  A normal allocator reservation cannot prevent a training write.

## Can the EFI reservation describe the whole picture?

`xtx_guard_make_efi` computes the display plan and checks whether the
FreeBSD amdgpu EFI framebuffer size path can represent it. On a discrete
card use the CPU address of BAR0. MMHUB's FB_OFFSET does not supply that
address. A nonzero hint covers the full page-rounded prefix, including
any cursor beyond the image. Zero bytes on success means no hint is needed.

The prefix must fit the PCI window and the unsigned 32-bit end offset in
`amdgpu_gmc_efifb_size`. Even a 32 GiB BAR cannot represent a 4 GiB end
through this interface. `amdgpu_gmc_get_vbios_allocations` also drops a
reservation if it would leave less than 8 MiB of VRAM. Refuse the whole
hint on any of these limits. The original display planner can still
describe a larger footprint.

The helper neither publishes metadata nor reserves memory. Check its
return value before using any output. A refusal clears the whole result.
A successful size check preserves the training overlap flag and cannot
establish ownership, stable display state or the final allocator result.

Before using these results in a driver, recheck the display snapshot under
a stable owner, reject unavailable reset or thermal protection, and validate
DMA mappings independently. The tests perform no device access or submission.
