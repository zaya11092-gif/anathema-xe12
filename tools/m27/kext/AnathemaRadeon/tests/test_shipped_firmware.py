# SPDX-License-Identifier: MIT
"""The kext that installers carry (build.sh) needs AMD's firmware for every chip Info.plist offers it: stages that request
those images cannot complete without them."""

import ast
from pathlib import Path
import plistlib
import re
import sys
import unittest

RADEON = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(RADEON))
import fetch_firmware

# PCI device: the set of firmware files amdgpu asks for on it
FIRMWARE = {0x1638: "green_sardine", 0x15E7: "green_sardine", 0x1114: "krackan"}


class ShippedFirmware(unittest.TestCase):
    def setUp(self):
        self.shipped = re.search(r"\bRADEON_CHIPS=(\S+)", (RADEON / "build.sh").read_text()).group(1).split(",")

    def test_every_chip_of_the_plist_has_its_firmware(self):
        plist = plistlib.loads((RADEON / "Info.plist").read_bytes())
        ids = {int(i, 16) for p in plist["IOKitPersonalities"].values() for i in p.get("IOPCIMatch", "").split()}
        self.assertEqual({i >> 16 for i in ids}, set(FIRMWARE))
        self.assertEqual({i & 0xffff for i in ids}, {0x1002})
        self.assertEqual(sorted(self.shipped), sorted({FIRMWARE[i >> 16] for i in ids}))

    def test_every_file_is_pinned(self):
        tree = ast.parse((RADEON / "build.py").read_text())
        files = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "FW_SETS")
        for chip in self.shipped:
            for name in files[chip]:
                self.assertRegex(fetch_firmware.SETS[chip][name], r"^[0-9a-f]{64}$", name)

    def test_barcelo_goes_by_cezannes_rules(self):
        """A wrong list of power messages need not show in a run: Raven's holds one more than Cezanne's, which this driver never sends."""
        table = re.search(r"chips\[\] = \{\n(.*?)\n\};", (RADEON / "xkpi_amdgpu.c").read_text(), re.S).group(1)
        rows = {int(i, 16): (gen, rest) for i, gen, rest in re.findall(r'\{ (0x\w+), (\w+), "[^"]*", ([^}]*?) \}', table)}
        self.assertEqual(rows[0x1638], ("XKPI_GC9", "&xkpi_regs_dcn21, xkpi_smu12_rules"))
        self.assertEqual(rows[0x15E7], rows[0x1638])


if __name__ == "__main__":
    unittest.main()
