<!-- SPDX-License-Identifier: MIT -->
# RX 7900 XTX offscreen SDMA check

This optional client asks an initialized driver to copy 57,344 bytes between
two private buffers in GPU-accessible system memory. It tests one known
board (PCI 1002:744c, revision c8, subsystem 1eae:7901). It does not change
driver matching, load a driver, initialize hardware or access the display.

## Results to date

| Environment | Observation |
| --- | --- |
| Fedora, physical card with amdgpu | The original XTX-04 client completed one SDMA copy. The fence signaled and the payload, source and both guards passed verification. Linux reported GC 11.0.0 and SDMA 6.0.0. |
| Native Anathema, same board | The original client exited with status 2 before submission. No AnathemaRadeon service was available. A firmware framebuffer alone cannot run the test. |
| This revision on Fedora | Linux build and host tests passed with GCC and Clang, including host tests under ASan and UBSan. This revision has no live result or macOS build result yet. |

The Fedora result establishes a system-memory copy under Linux. Native
driver initialization, VRAM bandwidth, graphics rendering and Metal remain
untested by this check. The program rechecks identity and capability on
each connection. It never consumes saved device state.

## Host checks

From the repository root, use Bash, a C11 and C++17 toolchain and the
libdrm development headers. Set `LIBDRM_INC` to the directory containing
`amdgpu_drm.h` if libdrm is unavailable through pkg-config. Headers are
external dependencies. The host suite ran with versions 2.4.124 and 2.4.134.

```sh
bash AnathemaRadeon/tests/run_xtx_sdma.sh
CC=clang CXX=clang++ SANITIZE=1 bash AnathemaRadeon/tests/run_xtx_sdma.sh
```

The host suite never opens a GPU. It uses the repository's encoder,
submission-copy function, gate rules and andrm library with test doubles.

- Check 52 encoder plans and 160 refusals across SDMA 5.2 and 6.0.
- Exercise 10 valid and 14 rejected submission copies. Count all 23 frees.
- Exercise 28 mock transports, including failed queries, all-zero IP replies,
  an aliased mapping, a missing command-buffer mapping, invalid fence
  values, a timeout, a reset, an unmap failure and corrupted bytes.
- Replay 26 cases through andrm with simulated IOKit calls. The two direct
  pointer failures stay in the transport test. The replay separately
  checks 11 service or identity refusals and fails each of the three
  mappings before any submission.
- Exercise four more fence cases through andrm. A final poll can report
  completion, but a one-byte short copy must still fail verification.
  A transport error ends the wait immediately. A timeout remains the
  reported error even if the first CPU unmap fails. All four cases
  check that the client attempts every unmap and closes once. If a
  simulated close error follows the timeout, both diagnostics must appear.

## Optional client

```sh
out=$(mktemp -d)
bash AnathemaRadeon/user/xtx/build.sh "$out"
```

The build never runs the client. On Linux it uses a single matching
amdgpu render node. On macOS it requires exactly one accessible
AnathemaRadeon service. The client uses its own IOKit binding to count
services before opening one and the repository's andrm code for requests.

On Anathema, a successful `andrm_info` reply prints the connected function
to stderr before the board check. For example, if the only service belongs
to a 610M, the line shows `1002:13c0` and the XTX check stops. Compare the
bus, slot and function with the PCI inventory from the same boot. The line
alone says nothing about the display owner or whether a copy ran.

Run `"$out/xtx" --probe` as a regular user on an initialized driver.
This is the default mode. When both hardware IP queries succeed, stderr
shows each block version and discovery value separately, the advertised
SDMA ring mask, and the start and size alignments for its command buffer
in bytes. A zero mask means no SDMA ring was advertised. A successful query
can return all zeros for an unavailable block. If either query fails the
client omits this line. Even a nonzero mask cannot establish that a copy
completed.

The client checks the board, GC 11.0, SDMA 6.0, ring 0 and address and
packet alignment without allocating buffers or submitting.
Stop if the probe fails. A successful probe alone cannot prove execution.

Only `--copy` requests hardware work. Reserve that option for a known
supported driver and save work first. It repeats the probe, allocates
three private 64 KiB GTT objects and submits one COPY_LINEAR packet with
a trailing NOP. It sets a two-second fence deadline. Driver calls can
still stall beyond that deadline. Success requires a healthy context,
the full payload, unchanged 4 KiB guards at each end, an intact source
and command, and successful mapping cleanup. Check exit status as well
as the result text. If the client cannot open a matching connection, it
exits with status 2. Once connected, a probe or copy error gives status 3.
If closing the connection fails, status 4 takes precedence and any
earlier error is also printed.
