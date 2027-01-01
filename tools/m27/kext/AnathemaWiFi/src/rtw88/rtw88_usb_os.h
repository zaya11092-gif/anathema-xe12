/*
 * rtw88_usb_os.h: what linux/usb.c needs from the system: control requests, and transfers over memory that is there from the start.
 * rtw88_usb_xnu.cpp in the kext, test/rtw88/usb_host.c on a normal machine.
 *
 * Pipe 0 is the bulk-in endpoint, 1 to 4 are the bulk-out ones in the order of their descriptors. Each has slots: a piece of memory
 * that is with us or under way. The end of a transfer is noted without the card lock and ends in rtw_os_kick(); linux/usb.c then
 * asks with rtw_os_usb_done(). All of these are called with the card lock held, and none but control and clear may sleep.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef RTW88_USB_OS_H
#define RTW88_USB_OS_H
#ifdef __cplusplus
#include <stdint.h>
extern "C" {
typedef uint8_t rtw_u8; typedef uint16_t rtw_u16; typedef uint32_t rtw_u32;
#else
typedef u8 rtw_u8; typedef u16 rtw_u16; typedef u32 rtw_u32;
#endif
#define RTW_USB_PIPES 5
#define RTW_USB_IN 0
#define RTW_USB_SLOTS_IN 16
#define RTW_USB_SLOTS_OUT 4
#define RTW_USB_BYTES_IN 32768
#define RTW_USB_BYTES_OUT (20 * 1024)
/* a receive slot has so much memory behind the bytes that can come, always zero: a parser that looks a little too far finds that */
#define RTW_USB_BYTES_AFTER 512

struct rtw_usb_info {
	rtw_u8 speed;				/* 1: 12 Mbit/s, 2: 480 Mbit/s, 3: 5 Gbit/s and more */
	rtw_u8 ins, outs;			/* how many bulk endpoints; more than one in or four out are counted, not listed */
	rtw_u16 packet[RTW_USB_PIPES];		/* the largest packet of each pipe */
};
int rtw_os_usb_info(void *os, struct rtw_usb_info *i);
/* a vendor request (5) for LEN bytes at register REG: LEN, or -errno. -ENODEV: the device is gone and everything fails from now on */
int rtw_os_usb_control(void *os, int in, rtw_u16 reg, void *buf, rtw_u16 len, rtw_u32 ms);
void *rtw_os_usb_buffer(void *os, int pipe, int slot);
int rtw_os_usb_submit(void *os, int pipe, int slot, rtw_u32 len);	/* out: a transfer that fills its last packet gets an empty one behind it */
int rtw_os_usb_done(void *os, int pipe, int slot, rtw_u32 *len);	/* -EINPROGRESS, 0, or what went wrong. Again and again the same until the next submit */
void rtw_os_usb_abort(void *os, int pipe);				/* when it returns, none of the pipe's slots is under way */
int rtw_os_usb_clear(void *os, int pipe);				/* abort, and the endpoint takes transfers again, whatever stopped it */
#ifdef __cplusplus
}
#endif
#endif
