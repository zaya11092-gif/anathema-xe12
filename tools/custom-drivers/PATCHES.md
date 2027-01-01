# What this fork changes, file by file

Everything here is on top of upstream Anathema 0.1.5 (MIT, © Anathema contributors).
The goal: ship the custom driver stacks that upstream 0.1.5 does not carry —
**Intel Iris Xe graphics (11th/12th gen, plus Raptor Lake)**, **Bluetooth firmware**,
**USB trackpad** — plus the plumbing to build and install it all from a Windows PC.

## Drivers

- `crates/anathema-core/src/kc.rs`
  `OPTIONAL_KEXTS` grew from 14 to 17 entries: `AnathemaXe.kext`, `AnathemaBTFirmware.kext`,
  `AnathemaUSBTrackpad.kext` now link into the kernel collection when the installer's assets
  carry them. Also new: the `XE_DEVICES` table (the nine Xe-LP PCI device ids of
  `shared/xe_chips.h` in the drivers' repository) and `has_xe()` against a PCI probe.
  `kc::esp` appends `anametal=1` to the installed system's boot arguments when the install
  step found one of those cards — the experimental Xe driver runs from the first boot with
  no manual boot argument.
- `crates/anathema-core/src/build.rs`
  `Ctx.xe` field; at install time (`--installed`) the PCI devices are probed and the
  decision is logged ("Intel Xe-LP card, AnathemaXe on…"). The ESP build step's change
  stamp covers it, so a changed decision rebuilds the boot partition.
- `crates/anathema-core/data/compat.json`
  Hardware-check entries for the 11th/12th generation Iris Xe device ids, so the
  compatibility screen describes these cards honestly.
- `tools/m27/kext/` — the driver sources (from anathema-drivers, MIT, at the pinned
  commit with the 11th/12th gen Xe ids: Alder Lake-P `0x46a6/0x46a8/0x4626/0x4628`,
  Tiger Lake `0x9a40/0x9a49/0x9a78`, Raptor Lake `0xa7ad/0xa7a8`).

## Build-from-Windows fixes

- `crates/anathema-media/src/readat.rs`, `crates/anathema-media/src/apfs_edit/dev.rs`
  Windows `pread`/`pwrite` via `seek_read`/`seek_write` (port of the upstream 0.2.x fix),
  so the crate compiles on Windows.
- `tools/m27/kext/fetch_kernel_headers.py`
  Apple's SDK extracts on Windows now: symlinks that cannot be made are written as copies
  (with a segment-wise resolver that walks directory symlinks), paths Windows cannot hold
  are skipped, and `usr/include` availability headers land where the kernel headers expect them.
- `tools/m27/kext/portable/xnu_trap.h`
  `OS_PTRAUTH_SIGNED_PTR` / `OS_PTRAUTH_SIGNED_PTR_AUTH_NULL` / `XNU_PTRAUTH_SIGNED_FUNCTION_PTR`
  defined empty for LLVM clang on x86_64 (they are Apple-compiler-only, arm64e-only macros).
  `portable/clang++` is a plain copy of `portable/clang` (it is a symlink upstream, which
  Git on Windows materialises as a broken stub).
- `crates/anathema-setup/src/fat32.rs`
  8.3 short-name aliases are numbered (`~1`, `~2`, …) until unique instead of always `~1`,
  which collided and refused folders with similar licence filenames.

## Installer behaviour

- `tools/m27/gui/installer/src/platform/linux/disks.rs`
  The `UsbNotEmpty` refusal is gone: a USB drive that already holds data is offered as an
  install target like an internal drive — the same erase confirmation applies, and no
  "overwrite the whole drive with zeros on another computer" step is asked for.
  (The boot medium itself is still never offered.)

## Custom release signing (personal build)

- `crates/anathema-flash/src/sums.rs`, `download.rs`, `main.rs`
  This build accepts a second Ed25519 key next to the project's release key, so the
  modified installer image can be signed locally and flashed by the app; the
  `ANATHEMA_FLASH_BASE` / `ANATHEMA_FLASH_VERSION` environment variables are honoured in
  release builds to point the app at a local release folder. Official releases verify
  exactly as before.

## Tooling (`tools/custom-drivers/`)

- `patch/` — the initramfs patcher (`cpioall.py`, `cpiopatch.py`, `patch_initrd.py`),
  a FAT32 reader/writer helper (`fat.py`) and the post-write verifier (`verify_usb.py`).
- `cargo/mkstick` — rebuilds the ESP FAT32 and the GPT disk image with a given file tree
  (uses `anathema-setup`'s own `fat32`/`gpt` crates).
- `cargo/signer` — Ed25519 keygen and SHA256SUMS signer for a local release folder.
- `cargo/zcat` — pure-Rust zstd decompressor (ruzstd) for the unified kernel image's initrd.

## How the custom installer image is made

1. Build the changed kexts and the modified `anathema-core` for
   `x86_64-unknown-linux-musl` (see PATCHES above; zig cc works as the cross C compiler).
2. `patch_initrd.py` swaps both into the unified kernel image's initramfs.
3. Recompress with zstd, rebuild the EFI stub with `tools/m27/gui/image/mkefi.py`
   (it regenerates the `.sums` block hashes the boot stub verifies), lay out the
   ESP + GPT with `mkstick`.
4. Sign `SHA256SUMS` with `signer`, point `ANATHEMA_FLASH_BASE` at the folder,
   and the Anathema app flashes it like an official release — with the proper
   drive layout that lets the installer and a copy of macOS share one USB drive.
