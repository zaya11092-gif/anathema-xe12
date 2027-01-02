# What this fork changes, file by file

Everything here is on top of upstream Anathema's 0.2.0 work (`agent/020-tree`, MIT, © Anathema contributors).
The drivers' sources are vendored in `tools/m27/kext/` (anathema-drivers, MIT).

**State (2027-01-02): built and host-tested, not yet booted on an 11th or 12th generation PC.**

## Drivers

- AnathemaXe takes 11th gen Tiger Lake (`8086:9a40/9a49/9a78`) and 12th gen Alder Lake-P
  (`46a6/46a8/4626/4628`) beside Raptor Lake (`a7ad/a7a8`), and is carried: it links when the assets have it.
- A PC with one of these chips gets `anfb=7 anametal=2 anaiop=1 anxefb=1` from the installation
  (`crates/anathema-core/src/kc.rs`). Taking `anametal` out of `xargs.txt` turns it off.
- AnathemaCPPC turns on Intel's HWP on 11th gen and later, so the processor manages its own clock
  (`anxhwp=0` off, `anxhwp=1..255` sets the energy preference).
- The Intel Vulkan driver reads the real number of L3 banks instead of assuming four, and `build-anv.sh`
  links it signed and without the entry point names dyld would search for at every program start.
- AnathemaBTFirmware and AnathemaUSBTrackpad are carried.

AnathemaXe's Vulkan driver and the Metal layer are not put in by the installer: build them
(`tools/m27/virtio3d/mesa/anv/build-anv.sh`, `tools/m27/metal/build-macos.sh`) and add them by hand.

## Build-from-Windows fixes

- `tools/m27/kext/fetch_kernel_headers.py`: Apple's SDK extracts on Windows (symlinks become copies).
- `tools/m27/kext/portable/xnu_trap.h`: Apple-compiler-only pointer signing macros defined empty for LLVM.
- `tools/m27/kext/portable/clang++`: a copy of `portable/clang` (Git on Windows breaks the symlink).
- `crates/anathema-setup/src/fat32.rs`: 8.3 aliases are numbered (`~1`, `~2`, …) until unique.

## Installer behaviour

- `tools/m27/gui/installer/src/platform/linux/disks.rs`: a USB drive that holds data is offered as an
  install target, with the same erase confirmation as an internal drive. The boot medium is never offered.

## Custom release signing (personal build; relaxes a check)

- `crates/anathema-flash/src/sums.rs`, `download.rs`, `main.rs`: the flasher accepts a second Ed25519 key
  beside the project's release key, and honours `ANATHEMA_FLASH_BASE` / `ANATHEMA_FLASH_VERSION` in release
  builds. Whoever holds that second private key can sign an image this build will accept.

## Tooling (`tools/custom-drivers/`)

The tools that made the 0.1.5 custom installer image: `patch/`, `cargo/mkstick`, `cargo/signer`, `cargo/zcat`.
`README.md` there describes that 0.1.5 image.
