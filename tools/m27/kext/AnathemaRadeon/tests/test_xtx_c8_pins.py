# SPDX-License-Identifier: MIT
"""Exercise the optional offline checker using only temporary synthetic files."""

import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

RADEON = Path(__file__).resolve().parents[1]


class PinCheck(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.exe = self.root / "check"
        self.gpu = self.root / "amdgpu"
        self.gpu.mkdir()
        self.pins = []
        for i in range(11):
            data = bytes([i]) * (60 + i)
            name = f"sample_{i}.bin"
            (self.gpu / name).write_bytes(data)
            self.pins.append((name, len(data), bytearray(hashlib.sha256(data).digest())))

    def build(self, pins=None):
        flags = []
        if pins is not None:
            # Use the same include guard substitution as xtx_fw_files_test.c.
            header = self.root / "fixture.h"
            with header.open("w") as out:
                print('#include "xtx_fw_intake.h"', file=out)
                print('#define XTX_C8_PINS_H', file=out)
                print('static const struct xtx_fw_pin xtx_c8_pins[] = {', file=out)
                for name, size, digest in pins:
                    values = ",".join(map(str, digest))
                    print(f'{{"amdgpu/{name}", {size}, {{{values}}}}},', file=out)
                print("};", file=out)
            flags = ["-D_POSIX_C_SOURCE=200809L", "-I", RADEON / "probe", "-include", header]
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
                        "-Werror", *flags, RADEON / "tests/check_xtx_c8_pins.c",
                        RADEON.parent / "shared/fw_check.c", "-o", self.exe], check=True)

    def check(self, status, *args):
        run = subprocess.run([self.exe, *args], capture_output=True, text=True, timeout=5)
        self.assertEqual(run.returncode, status, run.stderr)
        return run.stdout + run.stderr

    def test_real_table_with_no_matching_files(self):
        self.build()
        output = self.check(1, self.root)
        self.assertIn("0/11", output)
        self.assertEqual(output.count("amdgpu/"), 11)

    def test_match_and_invalid_inputs(self):
        self.build(self.pins)
        self.assertIn("11/11", self.check(0, self.root))
        self.check(2)
        self.check(2, self.root, self.root)
        self.check(2, self.exe)
        self.check(2, self.gpu)
        (self.gpu / "sample_0.bin").rename(self.gpu / "alias")
        (self.gpu / "sample_0.bin").symlink_to("alias")
        self.assertIn("10/11", self.check(1, self.root))
        self.gpu.rename(self.root / "real")
        self.gpu.symlink_to("real")
        self.check(2, self.root)

    def test_bad_digest_size_and_missing_file(self):
        name, size, digest = self.pins[0]
        self.pins[0] = (name, size + 1, digest)
        _, _, digest = self.pins[1]
        digest[0] ^= 1
        (self.gpu / "sample_10.bin").unlink()
        self.build(self.pins)
        output = self.check(1, self.root)
        self.assertIn("sample_0.bin: size mismatch", output)
        self.assertIn("sample_1.bin: SHA-256 mismatch", output)
        self.assertIn("sample_10.bin:", output)
        self.assertIn("8/11", output)

    def test_missing_duplicate_or_invalid_pin(self):
        _, size, digest = self.pins[-1]
        invalid = ("../other.bin", size, digest)
        for pins in (self.pins[:-1], self.pins[:-1] + self.pins[:1], self.pins[:-1] + [invalid]):
            self.build(pins)
            self.assertIn("11 distinct", self.check(2, self.root))


if __name__ == "__main__":
    unittest.main()
