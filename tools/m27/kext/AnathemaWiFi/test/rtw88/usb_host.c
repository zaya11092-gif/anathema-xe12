/* usb_host.c: no USB, for the tests that have the cards on PCI Express. test_usb.c has it. SPDX-License-Identifier: BSD-3-Clause */
#include "linux/main.h"
#include "rtw88_usb_os.h"
#define NONE __attribute__((weak))
NONE int rtw_os_usb_info(void *os, struct rtw_usb_info *i) { return -ENODEV; }
NONE int rtw_os_usb_control(void *os, int in, u16 reg, void *buf, u16 len, u32 ms) { return -ENODEV; }
NONE void *rtw_os_usb_buffer(void *os, int pipe, int slot) { return NULL; }
NONE int rtw_os_usb_submit(void *os, int pipe, int slot, u32 len) { return -ENODEV; }
NONE int rtw_os_usb_done(void *os, int pipe, int slot, u32 *len) { return -ENODEV; }
NONE void rtw_os_usb_abort(void *os, int pipe) {}
NONE int rtw_os_usb_clear(void *os, int pipe) { return -ENODEV; }
