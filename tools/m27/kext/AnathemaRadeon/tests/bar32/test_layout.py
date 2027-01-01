# SPDX-License-Identifier: MIT
"""Host-only check of the published X870 resource layout and two rejection cases."""
import unittest

GIB = 1 << 30
SIZE = 32 * GIB
BOOT = 0xe800000000
OS = 0x1000000000

def inside(base, size, start, length):
    return 0 < length <= size and base <= start and start-base <= size-length

class Handoff(unittest.TestCase):
    def test_separate_sizes(self):
        self.assertEqual(0xefffffffff - BOOT + 1, SIZE)
        self.assertEqual(0x17ffffffff - OS + 1, SIZE)
        self.assertEqual(0x180fffffff - OS + 1, SIZE + (256 << 20))
    def test_old_pointer(self):
        self.assertFalse(inside(OS, SIZE, BOOT, 1))
    def test_shared_bridge_is_not_bar0(self):
        self.assertTrue(inside(OS, SIZE, 0x17ffffffff, 1))
        self.assertFalse(inside(OS, SIZE, 0x17ffffffff, 2))
        self.assertFalse(inside(OS, SIZE, 0x1800000000, 1))
        self.assertTrue(inside(OS, SIZE + (256 << 20), 0x1800000000, 1))
if __name__ == '__main__':
    unittest.main()
