/* The built-in trackpad of MacBooks whose keyboard and trackpad hang on USB (MacBookAir7,2: 05ac:0291, moved to USB by the
 * firmware's method that AnathemaACPIPlatform calls). As a USB mouse it has one finger; this driver reads all of them and
 * hands them to macOS the way AnathemaI2CHID does for PC laptops (trackpad_device.h): Apple's own multitouch stack makes the
 * gestures. It takes the trackpad's interface only, the keyboard's stays with Apple's USB HID driver.
 *
 *   pad_format.h   the pad's protocol: the switch to fingers and back, the reports (functions without state, see pad_types.h)
 *   pad_follow.h   numbers the fingers where the pad doesn't
 *   this file      transfers, time, sleep, unplugging. Nothing of the protocol
 *
 * Who runs where:
 *  - start() switches the pad to fingers, if its format knows a switch at all (05ac:0291 needs none, and halts at the one of
 *    older pads). A refusal costs nothing: it is tried again, and finger reports count whether the switch worked or not
 *  - reads are asynchronous, one at a time. Their completion (heard) decodes, hands on and reads again, and never waits
 *  - everything that waits for the pad runs on one thread call (work): clearing a halt, switching again after sleep or when the
 *    pad has fallen back to a mouse by itself, with pauses growing to 5 s. Each request has a time limit
 *  - "guard" covers the fingers' state; no transfer is sent, aborted or waited for while it is held
 *  - no report for 100 ms: nothing touches it any more, whatever the last report said
 * Tests: test.sh (this file on a made-up USB, with a made-up format and with the pad's own; the format alone) */
#include <IOKit/IOService.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMessage.h>
// the SDK's own headers use these and define them nowhere
typedef uint64_t IOPMDriverAssertionID; typedef uint64_t IOPMDriverAssertionType; typedef uint32_t IOPMDriverAssertionLevel;
#include <IOKit/pwr_mgt/RootDomain.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDDeviceKeys.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>

#define TRACKPAD_CLASS AnathemaUSBTrackpadDevice
#define TRACKPAD_LOG "AnathemaUSBTrackpad: "
#include "../AnathemaI2CHID/trackpad_device.h"
#include "pad_format.h"
#include "../shared/anx_off.h"
#include "pad_follow.h"

enum { kRequestMs = 500, kEndMs = 200, kMostSteps = 16,
       kQuietMs = 100,                  // while something touches it the pad reports all the time: silence is a lift that got lost
       kFirstPauseMs = 100, kLongestPauseMs = 5000, kAfterSleepMs = 300,
       kOddOnes = 16 };                 // so many reports in a row that are none: it is a mouse again

class AnathemaUSBTrackpad : public IOService {
    OSDeclareDefaultStructors(AnathemaUSBTrackpad)
    IOUSBHostInterface *usb;            // while it is open
    IOUSBHostPipe *pipe;
    IOBufferMemoryDescriptor *buffer;
    IOUSBHostCompletion done;
    AnathemaUSBTrackpadDevice *device;
    PadAbout about;
    PadFollow follow;
    IOLock *guard;
    thread_call_t worker;
    thread_call_t ender;                // the end, where it may wait: never while macOS holds the work loop of USB
    IOLock *life;                       // the start and the end: a pad can be pulled while we still set it up
    volatile bool ended;                // under life
    IONotifier *power;
    uint32_t size;                      // of buffer: whole packets, more would be an error of the bus
    volatile bool over, asleep;
    volatile bool reading;              // a read is on its way
    volatile bool broken;               // the endpoint gave an error: clear it first
    volatile bool fingers;              // it gives fingers: switched, or needs no switch, or seen
    volatile bool aborting;             // by us, to begin again: no error
    PadRequest request;                 // ask()'s, not on the stack: the controller reads and writes them
    uint8_t answer[PadRequest::kMost];
    uint32_t heardAt;                   // nowTicks() of the last report
    uint16_t saidAt;                    // its own time
    volatile uint32_t tries;            // since the last good report
    uint32_t odd;                       // and reports that were none
    uint32_t again, errors, strange;    // in all, for the log

    void wake(uint32_t ms) {
        if (over || asleep) return;
        uint64_t when;
        clock_interval_to_deadline(ms, kMillisecondScale, &when);
        thread_call_enter_delayed(worker, when);
    }
    uint32_t pause() const { const uint32_t t = tries; return t < 6 ? (uint32_t)kFirstPauseMs << t : (uint32_t)kLongestPauseMs; }

    /* the whole switch, one request after the other. ending: over is set, and still this must go out */
    bool ask(bool on, uint32_t ms, bool ending = false) {
        PadRequest &r = request;
        size_t n = 0;
        for (unsigned step = 0; step < kMostSteps; step++) {
            r = PadRequest{};
            const PadStep s = pad_mode(about, on, step, answer, n, &r);
            if (s != kPadSend) return s == kPadDone;
            if ((!ending && over) || asleep || r.length > PadRequest::kMost) return false;
            const bool in = r.type & 0x80;
            StandardUSB::DeviceRequest q;
            q.bmRequestType = r.type;
            q.bRequest = r.request;
            q.wValue = r.value;
            q.wIndex = r.index;
            q.wLength = r.length;
            uint32_t got = 0;
            bzero(answer, sizeof(answer));
            const IOReturn e = usb->deviceRequest(q, in ? answer : r.bytes, got, ms);
            if (e != kIOReturnSuccess && !(in && e == kIOReturnUnderrun)) {
                if (!ending && errors++ < 5) IOLog("AnathemaUSBTrackpad: request %u of the switch failed: 0x%x\n", step, e);
                return false;
            }
            n = !in ? 0 : got < r.length ? got : r.length;
        }
        return false;
    }

    void read() {
        IOLockLock(guard);
        const bool go = !over && !asleep && !broken && !reading;
        if (go) reading = true;
        IOLockUnlock(guard);
        if (!go) return;
        const IOReturn e = pipe->io(buffer, size, &done, 0);
        if (e != kIOReturnSuccess) { reading = false; failed(e); }
    }
    void failed(IOReturn e) {
        if (over || asleep) return;
        broken = true;
        letUp();
        if (errors++ < 5) IOLog("AnathemaUSBTrackpad: read failed: 0x%x\n", e);
        wake(pause());
    }
    static void heard(void *owner, void *, IOReturn status, uint32_t n) {
        AnathemaUSBTrackpad *me = (AnathemaUSBTrackpad *)owner;
        me->reading = false;
        if (me->over || me->asleep || (status == kIOReturnAborted && me->aborting)) return;
        if (status != kIOReturnSuccess && status != kIOReturnUnderrun) return me->failed(status);
        IOLockLock(me->guard);
        const bool down = !me->over && !me->asleep && me->take(n < me->size ? n : me->size);
        const bool lost = me->odd >= kOddOnes;
        IOLockUnlock(me->guard);
        if (lost && me->fingers) {
            me->fingers = false;
            if (me->again++ < 5) IOLog("AnathemaUSBTrackpad: no finger reports any more, switching it again\n");
            me->wake(me->pause());
        } else if (down) me->wake(kQuietMs);
        me->read();
    }
    /* guard held. One report; true: fingers or the button are down */
    bool take(size_t n) {
        PadFrame f = {};
        if (!n) return device->touched();
        if (!pad_decode(about, (const uint8_t *)buffer->getBytesNoCopy(), n, &f) || f.count > PadFrame::kMost) {
            if (strange++ < 3) IOLog("AnathemaUSBTrackpad: a report of %u bytes is no finger report\n", (unsigned)n);
            if (odd < kOddOnes && ++odd == kOddOnes) { device->reset(); follow.forget(); }
            return device->touched();
        }
        odd = 0;
        tries = 0;
        heardAt = nowTicks();
        fingers = true;                 // whatever became of the switch
        // the same silence by the pad's own clock, if our thread came too late to see it: these are new fingers, whatever their numbers
        if (about.timed && (uint16_t)(f.time - saidAt) >= kQuietMs * 10 && device->touched()) { device->reset(); follow.forget(); }
        saidAt = f.time;
        if (!about.numbered) follow.take(about, &f);
        TouchFrame t = {};
        t.clock = nowTicks();
        t.scan = about.timed ? f.time : (uint16_t)t.clock;
        t.button = f.button;
        for (unsigned i = 0; i < f.count && t.count < Touchpad::kSlots; i++) {
            const PadFrame::Finger &p = f.finger[i];
            // One that only comes near is no touch yet: told as one, a finger that grazes the pad and leaves is a click, and two of
            // them beside a two-finger tap make a double tap of it (Safari zoomed where the menu should open). One that is down
            // stays down whatever the pad calls it: gone for a frame and back would be two taps as well. Nor is a press ever lost
            if (p.near && !f.button && !holds(p.id)) continue;
            t.finger[t.count++] = {p.id, true, p.palm, inside(p.x, about.minX, about.maxX), inside(p.y, about.minY, about.maxY)};
        }
        device->take(t);
        return device->touched();
    }
    // was this finger down in the last frame told? After every reset none was
    bool holds(uint32_t id) const {
        for (unsigned k = 0; k < TouchTrack::kPlaces; k++) if (device->track.mask >> k & 1 && device->track.place[k].id == id) return true;
        return device->led && device->leader == id;
    }
    static int32_t inside(int32_t v, int32_t low, int32_t high) { return v < low ? low : v > high ? high : v; }

    void afresh() {
        aborting = true;
        pipe->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted);
        aborting = false;
        if (pipe->clearStall(true) != kIOReturnSuccess) pipe->clearStall(false);        // it didn't take it: our side at least
    }
    static void work(thread_call_param_t owner, thread_call_param_t) {
        AnathemaUSBTrackpad *me = (AnathemaUSBTrackpad *)owner;
        if (me->over || me->asleep) return;
        if (me->broken) {
            me->afresh();
            if (me->over || me->asleep) return;
            me->broken = false;
            me->fingers = false;        // who knows what it still knows
        }
        if (!me->fingers) {
            me->fingers = me->ask(true, kRequestMs);
            IOLockLock(me->guard);
            me->odd = 0;
            IOLockUnlock(me->guard);
            me->tries++;
            if (!me->fingers) me->wake(me->pause());
        }
        me->read();
        IOLockLock(me->guard);
        const bool down = !me->over && !me->asleep && me->device->touched();
        const bool quiet = down && nowTicks() - me->heardAt >= kQuietMs * 10;
        if (quiet) { me->device->reset(); me->follow.forget(); }
        IOLockUnlock(me->guard);
        if (down && !quiet && me->fingers && !me->broken) me->wake(kQuietMs);
    }
    void letUp() {
        IOLockLock(guard);
        device->reset();
        follow.forget();
        IOLockUnlock(guard);
    }
    static IOReturn sleeps(void *target, void *, UInt32 type, IOService *, void *argument, vm_size_t) {
        AnathemaUSBTrackpad *me = (AnathemaUSBTrackpad *)target;
        if (type == kIOMessageSystemWillSleep) {
            if (argument) ((IOPowerStateChangeNotification *)argument)->returnValue = 0;     // nobody has to wait for us
            me->asleep = true;
            me->letUp();
        } else if (type == kIOMessageSystemHasPoweredOn) {
            me->broken = true;                  // the read that was on its way, and the switch: it may have lost its power
            me->tries = 0;
            me->asleep = false;
            me->wake(kAfterSleepMs);
        } else return kIOReturnUnsupported;
        return kIOReturnSuccess;
    }

    // the last word to macOS, while the device that says it still runs: IOKit stops that one before us
    void hush() {
        const bool first = !over;
        over = true;
        if (first && guard && device) letUp();
    }
    /* Once, whoever comes first. back: the pad is still there, make it the mouse it was for Apple's driver.
     * It waits for the worker, and that one waits for the work loop of USB in each request: never call it with that loop held.
     * macOS holds it in willTerminate, didTerminate and stop (12-29: a pad pulled while it was switched hung for good, and with it
     * the whole USB port and the next sleep) */
    void quit(bool back) {
        hush();
        IOLockLock(life);
        if (ended) { IOLockUnlock(life); return; }
        ended = true;
        if (power) { power->remove(); power = nullptr; }
        if (worker) thread_call_cancel_wait(worker);
        if (pipe) pipe->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted);
        if (worker) thread_call_cancel_wait(worker);        // a completion that was under way may have called it once more
        IOUSBHostInterface *u = usb;
        if (usb) {
            if (back && fingers && !asleep) ask(false, kEndMs, true);
            fingers = false;
            OSSafeReleaseNULL(pipe);
            usb = nullptr;
        }
        IOLockUnlock(life);
        if (u) u->close(this);          // the last thing: macOS waits for it and may stop us at once
    }
    static void ends(thread_call_param_t owner, thread_call_param_t) {
        AnathemaUSBTrackpad *me = (AnathemaUSBTrackpad *)owner;
        me->quit(false);
        me->release();
    }
    void letGo(bool back) {
        quit(back);
        if (worker) { thread_call_free(worker); worker = nullptr; }
        if (ender) {
            if (thread_call_cancel(ender)) release();       // it had not begun, and we have ended without it
            thread_call_free(ender);
            ender = nullptr;
        }
        OSSafeReleaseNULL(device);
        OSSafeReleaseNULL(buffer);
        if (guard) { IOLockFree(guard); guard = nullptr; }
    }
    static bool ours(IOService *provider, PadAbout *a) {
        IOUSBHostInterface *i = OSDynamicCast(IOUSBHostInterface, provider);
        IOUSBHostDevice *d = i ? i->getDevice() : nullptr;
        const StandardUSB::DeviceDescriptor *dd = d ? d->getDeviceDescriptor() : nullptr;
        const StandardUSB::InterfaceDescriptor *id = dd ? i->getInterfaceDescriptor() : nullptr;
        if (!id) return false;
        const PadInterface p = {id->bInterfaceNumber, id->bInterfaceClass, id->bInterfaceSubClass, id->bInterfaceProtocol};
        *a = PadAbout{};
        return pad_takes(OSSwapLittleToHostInt16(dd->idVendor), OSSwapLittleToHostInt16(dd->idProduct), p, a) &&
               a->longest && a->longest <= 4096 && a->maxX > a->minX && a->maxY > a->minY && a->width && a->height;
    }
    bool findPipe() {
        const StandardUSB::ConfigurationDescriptor *cd = usb->getConfigurationDescriptor();
        const StandardUSB::InterfaceDescriptor *id = usb->getInterfaceDescriptor();
        const StandardUSB::EndpointDescriptor *ed = nullptr;
        while (cd && id && (ed = StandardUSB::getNextEndpointDescriptor(cd, id, (const StandardUSB::Descriptor *)ed))) {
            const uint32_t packet = OSSwapLittleToHostInt16(ed->wMaxPacketSize) & 0x7ff;
            if ((ed->bmAttributes & 3) != 3 || !(ed->bEndpointAddress & 0x80) || !packet) continue;
            size = (about.longest + packet - 1) / packet * packet;
            pipe = usb->copyPipe(ed->bEndpointAddress);
            return pipe != nullptr;
        }
        return false;
    }
    bool begin(IOUSBHostInterface *from) {
        guard = IOLockAlloc();
        worker = thread_call_allocate(work, this);
        ender = thread_call_allocate(ends, this);
        if (!guard || !worker || !ender) return false;
        if (!from->open(this)) return false;
        usb = from;
        if (!findPipe()) { IOLog("AnathemaUSBTrackpad: no endpoint for reports\n"); return false; }
        buffer = IOBufferMemoryDescriptor::withCapacity(size, kIODirectionIn);
        if (!buffer) return false;
        done.owner = this;
        done.action = heard;
        done.parameter = nullptr;
        afresh();       // whoever read here before us (a driver unloaded by hand) may have left the ring where no read of ours is ever found
        fingers = ask(true, kRequestMs);        // refused: it is tried again, and the reports that come count all the same
        if (over) return false;                 // pulled already: nothing for macOS to see
        AnathemaUSBTrackpadDevice *d = OSTypeAlloc(AnathemaUSBTrackpadDevice);
        if (!d) return false;
        Touchpad &p = d->mt.pad;
        p.minX = about.minX; p.maxX = about.maxX; p.minY = about.minY; p.maxY = about.maxY;
        p.width = about.width; p.height = about.height;
        d->track.pad = p;
        d->transport = "USB";
        d->product = about.product;        // anathema-core's kc has Apple's personality for this one, without a motor
        d->alone = true;
        d->fingers = [](IOHIDDevice *) {};     // it gives fingers all the time
        d->location = 0x55540000u | about.product;
        // the interface takes this one too, and 27's IOHIDEventDriver matches it: the plain mouse, where Apple's trackpad driver is missing
        if (!d->init()) { d->release(); return false; }
        d->setProperty("HIDDefaultBehavior", "");
        if (!d->attach(this)) { d->release(); return false; }
        if (!d->start(this)) { d->detach(this); d->release(); return false; }
        device = d;                             // from here on the other threads may use it
        power = registerPrioritySleepWakeInterest(sleeps, this);
        if (!power) IOLog("AnathemaUSBTrackpad: no word about sleep, a trackpad that slept may stay a mouse\n");
        IOLog("AnathemaUSBTrackpad: %04x:%04x: a trackpad of %u x %u mm\n", about.vendor, about.product, about.width / 100, about.height / 100);
        device->registerService();
        registerService();
        read();
        if (!fingers) wake(kFirstPauseMs);
        return true;
    }

public:
    bool init(OSDictionary *properties = nullptr) override {
        return IOService::init(properties) && (life || (life = IOLockAlloc()));
    }
    IOService *probe(IOService *provider, SInt32 *score) override {
        PadAbout a;
        return !anxOff("usbtrackpad") && IOService::probe(provider, score) && ours(provider, &a) ? this : nullptr;
    }
    bool start(IOService *provider) override {
        if (!ours(provider, &about) || !IOService::start(provider)) return false;
        IOLockLock(life);
        const bool ok = !ended && begin(static_cast<IOUSBHostInterface *>(provider));
        IOLockUnlock(life);
        if (ok) return true;
        letGo(true);
        IOService::stop(provider);
        return false;                   // IOKit goes on to Apple's driver
    }
    // unloaded by hand, and pulled out
    bool terminate(IOOptionBits options = 0) override {
        IOService *p = getProvider();
        quit(p && !p->isInactive());
        return IOService::terminate(options);
    }
    bool willTerminate(IOService *provider, IOOptionBits options) override {
        hush();
        return IOService::willTerminate(provider, options);
    }
    // the pad goes: as long as we have it open its interface can't, and macOS stops us when we close it
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override {
        retain();
        if (!ender || ended || thread_call_enter(ender)) release();     // true: it was on its way already
        return IOService::didTerminate(provider, options, defer);
    }
    void stop(IOService *provider) override {
        letGo(!provider->isInactive());
        IOService::stop(provider);
    }
    void free() override {
        if (life) { letGo(false); IOLockFree(life); }
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(AnathemaUSBTrackpad, IOService)
