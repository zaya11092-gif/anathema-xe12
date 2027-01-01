/* A trackpad of ours as Apple's multitouch drivers know one: frames of fingers go in (TouchFrame), macOS makes the pointer and all
 * gestures itself. Shared by the kexts that read a touchpad; how the fingers come is theirs. A class name may exist once in the
 * kernel, so each kext names its own before the include:
 *   #define TRACKPAD_CLASS AnathemaTrackpad           the class
 *   #define TRACKPAD_LOG "AnathemaI2CHID: trackpad: "  before each log line: a literal, or the unified log drops the line
 * and has IOHIDDevice.h, IOBufferMemoryDescriptor.h, IOLib.h and clock.h included. */
#pragma once
#include "apple_trackpad.h"
#include "touch_track.h"
#define TRACKPAD_WITH(macro, ...) macro(__VA_ARGS__)       // so that the name is put in before it is made a string

static uint32_t nowTicks() {            // 100 us
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return (uint32_t)(ns / 100000);
}

class TRACKPAD_CLASS : public IOHIDDevice {
    TRACKPAD_WITH(OSDeclareDefaultStructors, TRACKPAD_CLASS)
public:
    AppleTrackpad mt;
    TouchTrack track = {};
    TouchAssembler assembler;
    const char *transport = "I2C";
    bool alone = false;                     // there is no mouse beside it: until multitouch is on it is one itself (plain)
    uint32_t location;
    uint16_t product;                       // its own number, for a personality of its own; 0 = the Magic Trackpad 2 it acts as
    uint8_t asked;                          // what feature report 1 was last asked about
    uint32_t refused;                       // reports already said no to, one log line each
    volatile bool on;                       // Apple's driver has switched multitouch on
    volatile bool switched;                 // and that is news to the thread that reads: what was down before is over
    void (*fingers)(IOHIDDevice *pad);      // asks the pad for fingers or for a mouse, as "on" says
    IOHIDDevice *device;                    // the pad, retained: Apple's driver may still ask when it is gone

    /* Its own work loop, never the pad's. macOS stops this device with the work loop of its provider held, and waits there for the
     * note about its publishing to end; that note takes this device's work loop. One and the same (a pad set up and gone within a
     * millisecond, seen after a sleep on 2026-12-29) and both wait for ever: the pad never comes back, ioreg hangs */
    IOWorkLoop *loop = nullptr;
    bool init(OSDictionary *properties = nullptr) override {
        return IOHIDDevice::init(properties) && (loop || (loop = IOWorkLoop::workLoop()));
    }
    IOWorkLoop *getWorkLoop() const override { return loop ? loop : IOHIDDevice::getWorkLoop(); }

    void free() override {
        IOWorkLoop *last = loop;            // IOHIDDevice's own things still hang on it
        OSSafeReleaseNULL(device);
        IOHIDDevice::free();
        OSSafeReleaseNULL(last);
    }

    IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override {
        *descriptor = IOBufferMemoryDescriptor::withBytes(AppleTrackpad::kDescriptor, sizeof(AppleTrackpad::kDescriptor), kIODirectionOut);
        return *descriptor ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    OSString *newTransportString() const override { return OSString::withCString(transport); }
    OSString *newManufacturerString() const override { return OSString::withCString("Apple Inc."); }
    OSString *newProductString() const override { return OSString::withCString("Trackpad"); }
    OSString *newSerialNumberString() const override { return OSString::withCString("Anathema"); }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(AppleTrackpad::kVendor, 32); }
    OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(product ? product : AppleTrackpad::kProduct, 32); }
    OSNumber *newVersionNumber() const override { return OSNumber::withNumber(0x804, 32); }
    OSNumber *newLocationIDNumber() const override { return OSNumber::withNumber(location, 32); }
    OSNumber *newPrimaryUsagePageNumber() const override { return OSNumber::withNumber(kHIDPage_GenericDesktop, 32); }
    OSNumber *newPrimaryUsageNumber() const override { return OSNumber::withNumber(kHIDUsage_GD_Mouse, 32); }

    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options = 0) override {
        const uint8_t id = options & 0xff;
        uint8_t b[2] = {};
        if (!report || report->prepare() != kIOReturnSuccess) return kIOReturnBadArgument;
        const bool whole = report->readBytes(0, b, 2) == 2;
        report->complete();
        if (id == 1 || (id == 2 && type == kIOHIDReportTypeFeature)) {
            if (!whole) return kIOReturnBadArgument;
            if (id == 1) { asked = b[1]; return kIOReturnSuccess; }
            if (on != (b[1] != 0)) {
                on = b[1] != 0;
                switched = true;
                IOLog(TRACKPAD_LOG "multitouch %s\n", b[1] ? "on" : "off");
                fingers(device);
            }
            return kIOReturnSuccess;
        }
        // click strength and the like: this pad has none of it, and "yes" would be a lie
        const uint32_t bit = 1u << (id & 31);
        if (!(refused & bit)) { refused |= bit; IOLog(TRACKPAD_LOG "report %u (type %d) refused, no such setting here\n", id, (int)type); }
        return kIOReturnUnsupported;
    }
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType, IOOptionBits options = 0) override {
        const uint8_t id = options & 0xff;
        uint8_t out[AppleTrackpad::kFeatureMax];
        const size_t n = id == 1 ? mt.answer(asked, out) : mt.feature(id, out);
        if (!n || !report) return kIOReturnUnsupported;
        report->writeBytes(0, out, n);
        return kIOReturnSuccess;
    }
    void emit(const AppleTrackpad::Reports &r) {
        for (unsigned i = 0; on && i < r.count; ++i) {
            IOBufferMemoryDescriptor *d = IOBufferMemoryDescriptor::withBytes(r.bytes[i], r.length[i], kIODirectionOut);
            if (d) { handleReport(d, kIOHIDReportTypeInput, 0); d->release(); }
        }
    }
    // with multitouch off nobody hears of a lift: without this the finger is there again when it comes back on
    void news() {
        if (!switched) return;
        if (on) { switched = false; if (held) { held = false; led = false; } reset(); }
        else if (alone) { switched = false; led = false; track = TouchTrack{}; track.pad = mt.pad; mt.mask = 0; mt.pressed = false; }
    }
    void feed(const uint8_t *p, size_t n) {
        news();
        if (assembler.take(mt.pad, p, n, nowTicks())) track.take(assembler.frame, tell());
    }
    // the same for a pad whose reports are no HID reports
    void take(const TouchFrame &f) {
        news();
        if (on) track.take(f, tell());
        else if (alone) plain(f);
    }
    /* A mouse of the finger that was down first and the button, for as long as nobody has switched multitouch on: Apple's driver
     * isn't there yet, or not in this macOS at all */
    void plain(const TouchFrame &f) {
        int dx = 0, dy = 0, k = -1;
        for (unsigned i = 0; i < f.count && i < Touchpad::kSlots; i++) {
            if (!f.finger[i].tip || f.finger[i].palm) continue;
            if (k < 0 || (led && f.finger[i].id == leader)) k = (int)i;
        }
        if (k >= 0) {
            const int x = mt.unitsX(f.finger[k].x), y = mt.unitsY(f.finger[k].y);      // 0.02 mm, y upwards
            if (led && f.finger[k].id == leader) {
                restX += x - lastX; restY += lastY - y;
                dx = step(restX); dy = step(restY);
            } else restX = restY = 0;
            leader = f.finger[k].id; lastX = x; lastY = y;
        }
        led = k >= 0;
        if (!dx && !dy && f.button == held) return;
        held = f.button;
        const uint8_t b[8] = {AppleTrackpad::kMouseReport, held, (uint8_t)dx, (uint8_t)dy};
        IOBufferMemoryDescriptor *d = IOBufferMemoryDescriptor::withBytes(b, sizeof(b), kIODirectionOut);
        if (d) { handleReport(d, kIOHIDReportTypeInput, 0); d->release(); }
    }
    static int step(int &rest) {            // 0.06 mm a count, about 400 to the inch
        int n = rest / 3;
        n = n > 127 ? 127 : n < -127 ? -127 : n;
        rest -= n * 3;
        return n;
    }
    bool led = false, held = false;
    uint32_t leader = 0;
    int lastX = 0, lastY = 0, restX = 0, restY = 0;
    // it was read, and had nothing new (repeats: only what it said last). Only then may a rest or a lost lift be guessed at:
    // a report that waits behind a late interrupt is no lost one
    void nothing(bool repeats, bool gone) { news(); track.nothing(nowTicks(), repeats, gone, tell()); }
    void reset() {
        assembler.missing = 0;
        track.reset(tell());
        if (alone && !on) plain(TouchFrame{});      // a button that is down goes up
    }
    bool touched() const { return track.down() || led || held; }
    struct Tell {
        TRACKPAD_CLASS *to;
        void operator()(const TouchFrame &f) const {
            AppleTrackpad::Reports r;
            to->mt.convert(f, r);
            to->emit(r);
        }
    };
    Tell tell() { return {this}; }
};
TRACKPAD_WITH(OSDefineMetaClassAndStructors, TRACKPAD_CLASS, IOHIDDevice)
