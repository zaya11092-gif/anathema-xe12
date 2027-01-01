<!-- SPDX-License-Identifier: MIT -->
# Navi 31 revision C8 firmware model

Run from `AnathemaRadeon` on a host with the Clang sanitizer runtimes.

```sh
CC=clang CXX=clang++ bash probe/host-tests/run_xtx_fw_intake.sh
CC=clang bash tests/run_xtx_fw_files.sh
```

The intake test uses a digest callback double. The file-provider test
uses the existing host SHA-256 implementation and synthetic files in a
temporary directory. It covers missing or changed files, partial reads,
link and ownership checks, bounded waits, concurrent lookups and teardown.
A lookup holds its bytes until the caller releases them exactly once.
The model rejects saturated borrow counts. A release at zero prevents
future lookups and unloads. Readiness and the number of active references
share one atomic state. An unload that finds a reference leaves that state
unchanged, and a lookup outside the manifest never takes a reference.
The counter cannot distinguish a duplicate release from another user's
release while other references are outstanding.

The reference profile for PCI `1002:744c` revision C8 assumes PSP loading,
GC 11.0.0, MES scheduler 2 and SDMA 6.0.0. Eleven names, sizes and hashes
in `probe/xtx_c8_pins.h` describe the selected PSP, SMU, graphics, MES
and SDMA images from linux-firmware revision
`6569e83cfaab540272bc7ae4a28957a00e9f8d1a`. No payloads are included.
The model requires the complete set and validates the two adjacent SDMA
thread images. It rejects an unlisted fallback scheduler.

No kernel provider is connected. Before integrating one, verify the
profile against live discovery, review the manifest independently and
enforce path ownership and link checks on every open. Keep downloads and
firmware embedding out of the driver build. A verified set alone cannot
authorize a GPU reset, firmware upload or SDMA submission.

## Optional offline comparison with linux-firmware

From `AnathemaRadeon`, use a local linux-firmware 20261224 tree at the
revision above. Pass the directory containing `amdgpu/`. The checker
expects regular, uncompressed `.bin` files and refuses symlinks for
`amdgpu` and the files inside it. Recompile after changing the pins.

```sh
(
    set -eu
    tmp=$(mktemp -d)
    trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
    cc -std=c11 -Wall -Wextra -Werror tests/check_xtx_c8_pins.c ../shared/fw_check.c -o "$tmp/check"
    "$tmp/check" /path/to/linux-firmware
)
```

The host program reads the 11 entries compiled from `probe/xtx_c8_pins.h`
and reports every missing file, size mismatch or SHA-256 mismatch. Exit
status 0 means all 11 matched, 1 means a file failed and 2 indicates an
invalid invocation, folder or manifest. This checks agreement with the
supplied files only. It does not authenticate the source, download files
or access the GPU.

To test the checker with temporary synthetic files and Python 3, run
`python3 -IB tests/test_xtx_c8_pins.py`. This test needs no firmware.
