# AnathemaXe: Intel Xe-LP graphics (experimental)

**Experimental.** Nothing happens without the boot argument `anametal`, and it matches two chips only: `8086:a7ad`
(Raptor Lake, Intel Core 3 100U) and `8086:a7a8` (Core i5-13420H, see "Known limits"). The rest of this
paragraph is about a7ad. An earlier version of this code ran on one laptop with that chip, an HP 14 inch: the
macOS 27.3 desktop drawn by the GPU, through AnathemaMetal and Mesa's ANV. The version here is that code moved to the
current AnathemaAccel and AnathemaFB, with stricter checks in the user client. A first state of this version ran there too (December 28,
2026, a few minutes): the desktop and Discord on the GPU at the same time, no hang. **Since it was merged into the 0.2.0 branch
(December 30) it has not run on a real chip.** macOS started with it in QEMU, without such a chip.
The wait for a saved context (see "Known limits") is cured on the simulated chip only; the real laptop's run was made with the older state.

Two later fixes come from the laptop's own build, where they ran: programs take turns on an engine (before, a second
program's job could push the first one's off the engine, and that never ended), and the window server need not wait for the
GPU for each frame (dragging a window there went from 23-30 to 56-59 frames a second at 60 Hz).

AnathemaXe is the kernel half: address spaces, buffers, the render and the copy engine, sync objects, behind the
AnathemaGPU interface (`NVClean/src/uapi/AnathemaGPU.h`). The other parts:

- `AnathemaFB` (`hw_gen12.cpp`): the running display pipe, page flips and the panel's backlight on Gen12
- `AnathemaAccel`: the accelerator and display pipes for this chip
- Vulkan: Mesa's ANV with a backend for this driver, `tools/m27/virtio3d/mesa/anv` in the main repository
- Metal: AnathemaMetal on that Vulkan driver

## Building it into a system

It is in no installer: `crates/anathema-core/data/kexts.json` in the main repository says `"ship": "no"`. To work on it, from a checkout of
the main repository with this one as its submodule ([how](https://github.com/destinal/anathema/blob/agent/020-tree/docs/gpu-development.md)):

1. The kext alone: `tools/m27/kext/portable/build.sh tools/m27/kext/AnathemaXe`. Build AnathemaFB and AnathemaAccel from the same checkout.
2. Into the kernel collection: change AnathemaXe's `"ship"` to `"always"` and commit that on your own branch. `tools/release/parts.sh` then builds
   it with the others, and the image's build links it. (`"carried"` links it only if you put the kext into the assets yourself.)
   Two tests of anathema-core then fail on purpose, `what_this_version_ships` and the one for `docs/hardware.md`: what goes to users is
   decided by people. Leave them alone unless that is what you want to change.
3. The Vulkan driver, by hand: `tools/m27/virtio3d/mesa/anv/build-anv.sh DIR`, sign the library, and put it beside the other drivers in
   `AnathemaMetal-MARK.bundle/Contents/Resources/Vulkan/lib`. MARK is what `tools/m27/metal/mark.sh` prints; the Metal layer and
   AnathemaAccel must have the same one.

The kernel collection was linked and started that way in QEMU, with AnathemaXe put into the assets. An image made with step 2 hasn't been tried.

## Turning it on

Boot arguments `anfb=7 anametal=1 anaiop=1`; on a7a8 also `anxefb=1`. Off again: remove `anametal`.

All of it depends on AnathemaXe being in the kernel collection. Without it these arguments do nothing on the two chips: AnathemaFB and
AnathemaAccel leave them alone (`shared/xe_driver.h`), so `anametal=1` meant for another card changes nothing there.
With `anametal=1` only programs that ask for it get Metal; `anametal=2` gives it to all of them.

| boot argument | |
|---|---|
| `anxefb=1` | a7a8 only: AnathemaFB takes the screen there too. Without it the screen stays as the firmware set it and the processor draws the desktop. It is still asked for because only an earlier state has run there |
| `anxerender=0` | no render engine for programs, copies only |
| `anxebusy=0` | the window server's Metal waits for the GPU before it hands a frame over (live: `sysctl debug.anathema_xebusy`) |
| `anxenap=1000` | waiting callers look at the GPU every 1 ms instead of every 0.2 ms (live: `sysctl debug.anathema_xenap`) |
| `anmocs=0` | leaves the GPU's cache settings as the firmware had them |
| `anxefreq=0` | does not ask for the top clock |
| `anflip=0` | copies each frame to the screen instead of flipping to it (AnathemaFB) |
| `anxeself=1`, `2`, `4` (add them up) | tests at start: copy engine, user client, render engine. Results are properties of the GPU's PCI device: `ioreg -l \| grep anathema-xe` |

What it measures while running is in `ioreg -l | grep AnathemaXe` (clock, job times, refused calls).

## Known limits

- one laptop of each chip. a7ad: see above. a7a8: the start tests passed (`anxeself=7`: copy engine 200 of 200, render engine 200 of 200,
  user client 60 jobs), and Knap's tester reported the desktop drawn by the GPU with an earlier state and Knap's own variant of
  AnathemaFB: two starts of 5 to 6 minutes, 24 to 28 frames a second, no crash (`anfb=7 anametal=2 anaiop=1 anxefb=1`). The list is
  `shared/xe_chips.h`; other Xe-LP chips are left out on purpose until somebody runs them
- no interrupts: finished jobs are found by polling. The next job waits until the GPU says that it has saved the last one's context
  (`AnathemaXeSaves` in `ioreg` counts that), or for 0.4 ms after the job's end if it does not say so. Only the simulated chip has shown this
  so far: whether the real one writes that sign, and how long a save takes there, is not measured yet
- one job in flight per channel and per engine; no compute or video engine; no sleep and wake
- the GPU is asked for its top clock all the time, which costs battery
- a job that never ends holds the driver for 2 seconds before the engine is reset. If the engine does not come back from that, no more
  jobs run until the next start, and what the job could reach stays allocated
- no video decoding, no external displays

## Test without the hardware

`test/run.sh` runs the driver's own source, core and user client, on a made-up IOKit and a simulated chip. It also checks that
AnathemaFB and AnathemaAccel leave both chips alone when the switch or the driver is missing (`test/off_test.sh`).

## Origin

Our own code, MIT. `xe_lrc_tables.inc` and the cache tables in `AnathemaXe.cpp` are data from the Linux xe driver (MIT,
Copyright Intel Corporation). The hardware facts are from Intel's public documentation and that driver.
