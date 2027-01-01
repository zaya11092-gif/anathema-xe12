# Anathema installer 0.1.5 with the custom driver stacks

This is the official `anathema-online-installer-0.1.5-x86_64.img.zst`
(SHA-256 of the original download verified against the release's SHA256SUMS)
with three driver stacks added that the official image does not carry:

| Driver | What it is |
|---|---|
| `AnathemaXe.kext` | Intel Xe-LP graphics: 12th gen Iris Xe (Alder Lake-P, 8086:46a6/46a8/4626/4628), 11th gen Tiger Lake (9a40/9a49/9a78) and Raptor Lake (a7ad/a7a8). Built from the `agent/020-tree` driver sources with the new device-id work. |
| `AnathemaBTFirmware.kext` | Bluetooth firmware loader for Intel / Realtek / MediaTek / Qualcomm-Atheros USB controllers. |
| `AnathemaUSBTrackpad.kext` | The built-in trackpad of the MacBookAir7,2. |

The keyboard (`AnathemaPS2`), I2C trackpad (`AnathemaI2CHID`, `AnathemaAMDGPIO`)
and Wi-Fi (`AnxWiFi80211`, `AnathemaWiFi`) stacks already ship in the official
image and are untouched.

## What was changed inside the image

- `EFI/BOOT/BOOTX64.EFI` — the initramfs inside the unified kernel image now
  carries the three `.kext` bundles in `opt/anathema/assets/`, and
  `opt/anathema/anathema-core` (the program that builds the kernel collection
  at install time) is replaced with a build of the same 0.1.5 sources whose
  driver list includes the three new kexts. The stub's `.sums` block hashes
  were regenerated (the stub verifies them at every boot), and the installer's
  hardware check now turns the Xe driver on by itself (`anametal=1` in the
  installed system's boot arguments) when the PC being installed has a matched
  Iris Xe card. Without such a card nothing is enabled.
- Everything else in the image is byte-identical to the official release.

## How to use it

**With the Anathema app (recommended — it lays the stick out so the installer
and a copy of macOS share the same USB drive, and verifies the write):**

1. Run `Anathema-windows-x64-0.1.5\Anathema.exe`. This build's flash helper
   accepts the custom image: it was signed with a personal key, and this
   personal build embeds that key next to the project's release key.
2. The app is pointed at the local `release\` folder by the user environment
   variables `ANATHEMA_FLASH_BASE=C:\Users\user\Downloads\anathema-custom-drivers\release`
   and `ANATHEMA_FLASH_VERSION=0.1.5` (already set with `setx`; new processes
   pick them up — log out/in if the app still fetches the official image).
3. Pick the USB stick (32 GB or larger), confirm, and let it write.
4. Boot the stick on the target PC in UEFI mode. The installer downloads
   macOS from Apple and builds the system, linking the drivers above into the
   kernel collection. On a PC with 12th-gen Iris Xe graphics the Xe driver
   engages from the first boot; the desktop itself still draws through the
   safe firmware framebuffer (the untested GPU display path needs the extra
   boot argument `anxefb=1`, which is deliberately not set).

**Without the app:** write `release\anathema-online-installer-0.1.5-x86_64.img.zst`
to the stick with Rufus/Etcher as a raw image (GPT/UEFI).

The `release\` folder holds the signed local "release": the custom image under
the exact filename the app expects, the official `installer-manifest.json`,
and `SHA256SUMS` + `SHA256SUMS.sig` signed with
`signing-key-private.txt` (a throwaway key made for this build — keep it
private; anyone holding it can sign images this build will accept).

## Honest status

- The kext binaries are real Mach-O x86_64 kernel extensions built with LLVM
  clang against Apple's macOS 27.3 Kernel.framework headers and linked with
  the project's own `anathema-kextld`. Symbol resolution is checked again at
  install time against Apple's Kernel Debug Kit and a collection with
  unresolved symbols is refused.
- No part of this has run on real 12th-gen hardware — AnathemaXe has only ever
  run on one Raptor Lake-U laptop (same Xe-LP GPU IP as Alder Lake). Expect
  the GPU service to come up; GPU-accelerated apps additionally need the
  Metal/Vulkan layer from a release build, which the online install fetches
  from the project's releases.
- If a boot fails, remove `anametal=1` from the stick's
  `anathema/cmdline.txt` (plain text on the FAT partition, editable from
  Windows) and reinstall.
