/*
 * rtw88_usb_xnu.cpp: rtw88_usb_os.h with macOS's IOUSBHostFamily. The bus object of the front end has the interface open; here are its
 * pipes and the memory of the transfers. One stick at a time, as everything of the Realtek driver.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <sys/errno.h>
#include "rtw88_usb_os.h"
#include "rtw88_usb_xnu.h"

#define LOG(f, ...) IOLog("AnathemaWiFi: usb: " f "\n", ##__VA_ARGS__)
extern "C" void rtw_os_kick(void);
/* the numbers of the driver's side (rtw89/include): not all are macOS's */
enum { kInProgress = 115, kTimedOut = 110, kOverflow = 75, kCanceled = 125 };

namespace {

struct Slot {
	IOBufferMemoryDescriptor *md;
	IOUSBHostCompletion done;
	volatile SInt32 left;                   /* transfers of it under way: one, or two with an empty packet behind */
	volatile int err;
	volatile uint32_t len;
};

struct Stick {
	IOUSBHostInterface *intf;
	IOUSBHostPipe *pipe[RTW_USB_PIPES];
	Slot slot[RTW_USB_PIPES][RTW_USB_SLOTS_IN];
	struct rtw_usb_info info;
	IOLock *io;                             /* a transfer is begun, or they are all called back. No completion takes it */
	volatile bool gone;
} stick;
volatile UInt32 taken;
volatile SInt32 leaving;	/* threads inside rtw88_usb_gone() */
volatile bool closing;

int slots(int p) { return p ? RTW_USB_SLOTS_OUT : RTW_USB_SLOTS_IN; }

int error(IOReturn r)
{
	switch (r) {
	case kIOReturnSuccess: return 0;
	case kIOReturnNoDevice: case kIOReturnNotAttached: case kIOReturnOffline: return -ENODEV;
	case kIOReturnAborted: return -kCanceled;
	case kIOReturnTimeout: case kIOReturnNotResponding: return -kTimedOut;
	case kUSBHostReturnPipeStalled: return -EPIPE;
	case kIOReturnOverrun: return -kOverflow;
	default: return -EIO;
	}
}

/* on the USB controller's work loop, without the card lock */
void ended(void *, void *param, IOReturn status, uint32_t bytes)
{
	Slot *s = (Slot *)param;
	if (status != kIOReturnSuccess && status != kIOReturnUnderrun)
		s->err = error(status);
	OSAddAtomic((SInt32)bytes, (volatile SInt32 *)&s->len);
	if (OSDecrementAtomic(&s->left) == 1)
		rtw_os_kick();
}

void callBack(int p)
{
	if (stick.pipe[p])
		stick.pipe[p]->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted);
}

} /* namespace */

bool rtw88_usb_open(IOUSBHostInterface *intf)
{
	if (!OSCompareAndSwap(0, 1, &taken))
		return false;
	closing = true;                         /* (rtw88_usb_gone() keeps out until all is there) */
	__sync_synchronize();
	while (leaving)
		IOSleep(1);
	bzero(&stick, sizeof stick);
	stick.intf = intf;
	intf->retain();
	stick.io = IOLockAlloc();
	const StandardUSB::ConfigurationDescriptor *cd = intf->getConfigurationDescriptor();
	const StandardUSB::InterfaceDescriptor *id = intf->getInterfaceDescriptor();
	const StandardUSB::EndpointDescriptor *ed = nullptr;
	bool good = stick.io != nullptr;
	while (good && cd && id && (ed = StandardUSB::getNextEndpointDescriptor(cd, id, (const StandardUSB::Descriptor *)ed))) {
		if (StandardUSB::getEndpointType(ed) != kIOUSBEndpointTypeBulk)
			continue;
		uint8_t addr = StandardUSB::getEndpointAddress(ed);
		bool in = addr & 0x80;
		int p = in ? RTW_USB_IN : 1 + stick.info.outs;
		if (in ? stick.info.ins++ != 0 : stick.info.outs++ >= RTW_USB_PIPES - 1)
			continue;
		stick.pipe[p] = intf->copyPipe(addr);
		if (!stick.pipe[p]) {
			LOG("no pipe for endpoint %02x", addr);
			good = false;
			break;
		}
		if (!stick.info.speed) {
			uint8_t v = stick.pipe[p]->getSpeed();
			stick.info.speed = v >= kUSBHostConnectionSpeedSuper ? 3 : v == kUSBHostConnectionSpeedHigh ? 2 : 1;
		}
		stick.info.packet[p] = stick.info.speed == 3 ? 1024 : stick.info.speed == 2 ? 512 : 64;      /* bulk endpoints have no choice */
		for (int i = 0; good && i < slots(p); i++) {
			Slot *s = &stick.slot[p][i];
			size_t n = in ? RTW_USB_BYTES_IN + RTW_USB_BYTES_AFTER : RTW_USB_BYTES_OUT;
			s->md = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut, n, PAGE_SIZE);
			if (!s->md) {
				LOG("no memory for transfers");
				good = false;
				break;
			}
			bzero(s->md->getBytesNoCopy(), n);
			s->done.owner = nullptr;
			s->done.action = ended;
			s->done.parameter = s;
		}
	}
	if (good && stick.info.ins && stick.info.outs) {
		closing = false;
		__sync_synchronize();
		if (intf->isInactive())
			stick.gone = true;
		return true;
	}
	if (good)
		LOG("%u endpoints in and %u out: not a stick we know", stick.info.ins, stick.info.outs);
	rtw88_usb_close();
	return false;
}

/* when nobody calls the functions below any more */
void rtw88_usb_close(void)
{
	if (!stick.intf)
		return;
	closing = true;
	__sync_synchronize();
	while (leaving)
		IOSleep(1);
	if (stick.io) {
		IOLockLock(stick.io);
		stick.gone = true;
		IOLockUnlock(stick.io);
	}
	for (int p = 0; p < RTW_USB_PIPES; p++) {
		callBack(p);
		for (int i = 0; i < slots(p); i++) {
			/* (a completion's last look at its slot is when it counts down) */
			for (int ms = 0; stick.slot[p][i].left > 0 && ms < 1000; ms++)
				IOSleep(1);
			if (stick.slot[p][i].left > 0)
				LOG("a transfer of pipe %d never ended: its memory is not given back", p);
			else
				OSSafeReleaseNULL(stick.slot[p][i].md);
		}
		OSSafeReleaseNULL(stick.pipe[p]);
	}
	OSSafeReleaseNULL(stick.intf);
	if (stick.io)
		IOLockFree(stick.io);
	stick.io = nullptr;
	__sync_synchronize();
	taken = 0;
}

/* any thread, any time: INTF is being pulled */
void rtw88_usb_gone(IOService *intf)
{
	OSIncrementAtomic(&leaving);
	__sync_synchronize();
	if (!closing && taken && stick.intf == intf && stick.io) {
		IOLockLock(stick.io);
		stick.gone = true;
		IOLockUnlock(stick.io);
		for (int p = 0; p < RTW_USB_PIPES; p++)
			callBack(p);
		rtw_os_kick();
	}
	OSDecrementAtomic(&leaving);
}

extern "C" {

int rtw_os_usb_info(void *, struct rtw_usb_info *i)
{
	*i = stick.info;
	return stick.gone ? -ENODEV : 0;
}

int rtw_os_usb_control(void *, int in, uint16_t reg, void *buf, uint16_t len, uint32_t ms)
{
	if (stick.gone)
		return -ENODEV;
	StandardUSB::DeviceRequest req;
	req.bmRequestType = (in ? kDeviceRequestDirectionIn : kDeviceRequestDirectionOut) | kDeviceRequestTypeVendor | kDeviceRequestRecipientDevice;
	req.bRequest = 5;
	req.wValue = reg;
	req.wIndex = 0;
	req.wLength = len;
	uint32_t done = 0;
	IOReturn r = stick.intf->deviceRequest(req, buf, done, ms);
	if (stick.gone)
		return -ENODEV;
	return r == kIOReturnSuccess || r == kIOReturnUnderrun ? (int)done : error(r);
}

void *rtw_os_usb_buffer(void *, int p, int i)
{
	return stick.slot[p][i].md ? stick.slot[p][i].md->getBytesNoCopy() : nullptr;
}

int rtw_os_usb_submit(void *, int p, int i, uint32_t len)
{
	Slot *s = &stick.slot[p][i];
	if (!stick.pipe[p] || !s->md || s->left > 0)
		return -EINVAL;
	bool more = p && len % stick.info.packet[p] == 0;       /* the stick would wait for the rest */
	IOLockLock(stick.io);
	IOReturn r = kIOReturnNoDevice;
	if (!stick.gone) {
		s->err = 0;
		s->len = 0;
		s->left = more ? 2 : 1;
		__sync_synchronize();
		r = stick.pipe[p]->io(s->md, len, &s->done, 0);
		if (r != kIOReturnSuccess) {
			s->left = 0;
		} else if (more) {
			IOReturn z = stick.pipe[p]->io(s->md, 0, &s->done, 0);
			if (z != kIOReturnSuccess)
				ended(nullptr, s, z, 0);        /* (its own end is still to come) */
		}
	}
	if (r != kIOReturnSuccess)
		s->err = error(r);
	IOLockUnlock(stick.io);
	return error(r);
}

int rtw_os_usb_done(void *, int p, int i, uint32_t *len)
{
	Slot *s = &stick.slot[p][i];
	if (s->left > 0)
		return -kInProgress;
	__sync_synchronize();
	*len = s->len;
	return s->err;
}

/* (the card lock is held: nobody submits meanwhile) */
void rtw_os_usb_abort(void *, int p) { callBack(p); }

/*
 * macOS keeps CLEAR_FEATURE(ENDPOINT_HALT) from a driver: only clearStall(true) sends it, and waits five seconds for a stick that is
 * silent, with the card lock held. linux/usb.c has asked it for a register before, with a short time-out.
 */
int rtw_os_usb_clear(void *, int p)
{
	if (stick.gone || !stick.pipe[p])
		return -ENODEV;
	callBack(p);
	IOReturn r = stick.pipe[p]->clearStall(true);
	if (r == kUSBHostReturnPipeStalled)             /* the stick refuses the request: our side can still start over */
		r = stick.pipe[p]->clearStall(false);
	return error(r);
}

} /* extern "C" */
