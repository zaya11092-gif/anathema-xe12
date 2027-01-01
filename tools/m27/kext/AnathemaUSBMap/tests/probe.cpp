// SPDX-License-Identifier: MIT
// Synthetic device-tree entries only. No USB driver, controller or enumeration.
#include <cassert>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <vector>

#ifdef NDEBUG
#error "Assertions required"
#endif

using SInt32 = int32_t;
using UInt32 = uint32_t;
#define OSDeclareDefaultStructors(name)
#define OSDefineMetaClassAndStructors(name, base)
#define OSDynamicCast(type, value) dynamic_cast<type *>(value)
static constexpr int gIODTPlane = 1;
static constexpr auto entry = "IOPCIDeviceDeviceTreeEntry";
static unsigned iterators, lookups, messages;
static void IOLog(const char *, ...) { ++messages; }

struct OSObject { virtual ~OSObject() = default; };
struct OSData : OSObject {
    uint8_t bytes[5];
    unsigned length;
    explicit OSData(UInt32 n, unsigned size = 4) :
        bytes{uint8_t(n), uint8_t(n>>8), uint8_t(n>>16), uint8_t(n>>24), 0}, length(size) {}
    unsigned getLength() const { return length; }
    const void *getBytesNoCopy() const { return bytes; }
};
struct OSIterator {
    const std::vector<OSObject *> &items;
    size_t pos = 0;
    OSObject *getNextObject() { return pos < items.size() ? items[pos++] : nullptr; }
    void release() { assert(iterators); --iterators; delete this; }
};
struct IORegistryEntry;
static IORegistryEntry *root;
struct IORegistryEntry : OSObject {
    OSObject *location = nullptr, *number = nullptr, *place = nullptr;
    std::vector<OSObject *> kids;
    bool unreadable = false;
    unsigned refs = 0;
    static IORegistryEntry *fromPath(const char *path, int plane) {
        assert(plane == gIODTPlane && !strcmp(path, "/anathema-usb"));
        ++lookups;
        if (root) ++root->refs;
        return root;
    }
    void release() { assert(refs); --refs; }
    virtual OSObject *getProperty(const char *key) {
        if (!strcmp(key, "pci-location")) return location;
        if (!strcmp(key, "usb-port-number")) return number;
        assert(!strcmp(key, "usb-port-location"));
        return place;
    }
    OSIterator *getChildIterator(int plane) {
        assert(plane == gIODTPlane);
        if (unreadable) return nullptr;
        ++iterators;
        return new OSIterator{kids};
    }
};
struct IOService : IORegistryEntry {
    virtual IOService *probe(IOService *, SInt32 *) { return nullptr; }
};
struct IOPCIDevice : IOService {
    unsigned fn, attempts = 0, countWrites = 0, count = 0;
    OSObject *bound = nullptr;
    bool failEntry = false, failCount = false;
    explicit IOPCIDevice(unsigned f) : fn(f) {}
    unsigned getBusNumber() { return 1; }
    unsigned getDeviceNumber() { return 3; }
    unsigned getFunctionNumber() { return fn; }
    OSObject *getProperty(const char *key) override {
        assert(!strcmp(key, entry));
        return bound;
    }
    bool setProperty(const char *key, IORegistryEntry *ctl) {
        assert(!strcmp(key, entry) && !bound && ctl);
        ++attempts;
        if (!failEntry) bound = ctl;
        return !failEntry;
    }
    bool setProperty(const char *key, unsigned n, unsigned bits) {
        assert(!strcmp(key, "anathema-usb-map-ports") && bits == 32 && bound);
        ++countWrites;
        if (!failCount) count = n;
        return !failCount;
    }
};
#include "../AnathemaUSBMap.cpp"

int main() {
    AnathemaUSBMap driver;
    auto probe = [&](IOService *provider) {
        SInt32 score = 7;
        messages = 0;
        assert(!driver.probe(provider, &score) && score == 7);
        assert(!iterators && (!root || !root->refs));
    };
    IOService other;
    IOPCIDevice first(0), second(1), missing(2), existing(1);
    IORegistryEntry tree, a, b, portA, port4, port19, previous;
    OSData loc0(0x10300), loc1(0x10301), four(4), high(19), spare(1);
    a.location = &loc0; b.location = &loc1;
    portA.number = &four; port4.number = &four; port19.number = &high; port19.place = &spare;
    a.kids = {&portA}; b.kids = {&port4, &port19};
    tree.kids = {&a, &b};
    existing.bound = &previous;
    probe(nullptr); probe(&other); probe(&existing);
    assert(!lookups && existing.bound == &previous && !existing.attempts && !existing.countWrites);
    probe(&second); // no root
    assert(lookups == 1 && !second.attempts);
    root = &tree;
    probe(&missing);
    assert(!missing.bound && !missing.attempts && !missing.countWrites);
    tree.unreadable = true; probe(&second);
    assert(messages && !second.attempts);
    tree.unreadable = false;
    b.unreadable = true; probe(&second);
    assert(messages && !second.attempts);
    b.unreadable = false;
    b.kids.clear(); probe(&second);
    assert(!second.attempts && !second.countWrites);
    b.kids = {&port4, &port19};

    // DT pci-location uses bus << 16 | device << 8 | function. Check all three independently.
    OSData shortLoc(0x10301,3), longLoc(0x10301,5), reg(0x11900);
    OSData otherBus(0x20301), otherDevice(0x10401);
    OSObject wrongType;
    OSObject *invalid[] = {nullptr, &wrongType, &shortLoc, &longLoc, &reg, &otherBus, &otherDevice};
    for (auto *value : invalid) {
        b.location = value;
        probe(&second);
        assert(!second.attempts && !second.countWrites);
    }
    b.location = &loc1;
    second.failEntry = true; probe(&second);
    assert(messages && second.attempts == 1 && !second.bound && !second.countWrites);
    second.failEntry = false; probe(&second);
    assert(second.bound == &b && second.count == 2 && second.countWrites == 1);
    // The probe forwards the whole entry. Port 19 retains its number and assigned location.
    assert(b.kids.size() == 2 && b.kids[1] == &port19);
    assert(port19.getProperty("usb-port-number") == &high && high.bytes[0] == 19);
    assert(port19.getProperty("usb-port-location") == &spare && spare.bytes[0] == 1);
    tree.kids = {&b, &a};
    probe(&first);
    assert(first.bound == &a && first.count == 1 && second.bound == &b);
    const auto before = lookups;
    probe(&second);
    assert(lookups == before && second.attempts == 2 && second.countWrites == 1);
    // The diagnostic count can fail even when the map entry was installed.
    IOPCIDevice noCount(1);
    noCount.failCount = true; probe(&noCount);
    assert(noCount.bound == &b && noCount.countWrites == 1 && !noCount.count);
}
