// SPDX-License-Identifier: MIT
// Exercise the compiled service logic with an in-memory transport. These
// stand-ins only describe our tests, with no SDK or kernel implementation.
#include "fixture.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

using UInt8 = uint8_t;
using SInt32 = int32_t;
using IOReturn = int;
using IOOptionBits = unsigned;
constexpr IOReturn kIOReturnSuccess = 0;
#define OSDeclareDefaultStructors(name)
#define OSDefineMetaClassAndStructors(name, base)
#define OSDynamicCast(name, object) dynamic_cast<name *>(object)
static std::string logs;
static void IOLog(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void IOLog(const char *format, ...) {
    char line[256];
    __builtin_va_list args;
    __builtin_va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    __builtin_va_end(args);
    logs += line;
}
struct OSObject {
    bool released = false;
    virtual ~OSObject() = default;
    void release() { assert(!released); released = true; }
};
struct OSNumber : OSObject {
    uint32_t unsigned32BitValue() { return 0x12340000; }
};
constexpr int gIOServicePlane = 1;
struct IOService : OSObject {
    IOService *parent = nullptr;
    unsigned parentLookups = 0;
    bool asmedia = false, xhcipci = false, inactive = false;
    virtual bool isInactive() { return inactive; }
    IOService *copyParentEntry(int plane) {
        assert(plane == gIOServicePlane && !released);
        ++parentLookups;
        return parent;
    }
    IOService *metaCast(const char *name) {
        if (!std::strcmp(name, "AppleASMediaUSBXHCI")) return asmedia ? this : nullptr;
        assert(!std::strcmp(name, "AppleUSBXHCIPCI"));
        return xhcipci ? this : nullptr;
    }

    IOService *owner = nullptr;
    bool available = true;
    unsigned opens = 0, closes = 0;
    virtual IOService *probe(IOService *p, SInt32 *) { return p ? this : nullptr; }
    virtual bool start(IOService *) { return available; }
    virtual bool willTerminate(IOService *, IOOptionBits) { return true; }
    virtual void stop(IOService *) {}
    bool open(IOService *s) {
        if (owner || !available) return false;
        owner = s;
        ++opens;
        return true;
    }
    bool isOpen(IOService *s) const { return owner == s; }
    void close(IOService *s) { assert(owner == s); ++closes; owner = nullptr; }
};
struct IOPCIDevice : IOService {
    unsigned reads = 0;
    uint32_t id = 0x24261b21;
    uint32_t configRead32(uint8_t off) {
        ++reads;
        assert(off == 0 || off == 4);
        return off == 0 ? id : 0x0406;
    }
    int getBusNumber() { return 0x73; }
    int getDeviceNumber() { return 0; }
    int getFunctionNumber() { return 0; }
};
struct IOUSBHostDevice : IOService {
    Descriptors d;
    OSNumber where;
    unsigned configs = 0;
    bool terminateOnLookup = false, terminateOnSet = false;
    uint8_t configured = 0;
    bool invalid = false, removeDuringSet = false;
    int rc = 0;
    bool isInactive() override { return invalid; }
    OSObject *copyProperty(const char *s) { assert(!std::strcmp(s, "locationID")); return &where; }
    const uint8_t *getDescriptor(uint8_t type, uint16_t &n, uint8_t which = 0) {
        if (type == 1) { assert(n == 18); return d.dev; }
        assert(type == 2 && which <= 1 && n == (which ? 80 : 39));
        return which ? d.data : d.first;
    }
    const uint8_t *getConfigurationDescriptor() {
        if (terminateOnLookup) assert(owner && owner->willTerminate(this, 0));
        return configured == 2 ? d.data : configured == 1 ? d.first : nullptr;
    }
    int setConfiguration(uint8_t value, bool publish) {
        assert(owner && !invalid && !configured && value == 2 && publish);
        ++configs;
        if (terminateOnSet) assert(owner->willTerminate(this, 0));
        if (removeDuringSet) invalid = true;
        configured = rc == 0 ? value : 0;
        return rc;
    }
};
#include "../src/Dock.cpp"

// Model the selector giving up its open while a provider call is in flight.
// A successful USB request alone cannot prove the selector still owns it.
static void reconnect() {
    SInt32 score = 0;
    for (const bool duringSet : {false, true}) {
        X870EthernetMode oldMode, newMode;
        IOUSBHostDevice oldDev, newDev;
        oldDev.terminateOnLookup = !duringSet;
        oldDev.terminateOnSet = duringSet;
        assert(oldMode.probe(&oldDev, &score) == &oldMode);
        const auto before = logs.size();
        assert(!oldMode.start(&oldDev));
        assert(!oldDev.invalid && !oldDev.owner && oldDev.opens == 1 && oldDev.closes == 1);
        assert(oldDev.configs == unsigned(duringSet));
        assert(logs.substr(before).find("ecm-selected") == std::string::npos);

        // Another client can open the old provider and a replacement may
        // start before the previous service gets stop().
        IOService other;
        assert(oldDev.open(&other));
        assert(newMode.probe(&newDev, &score) == &newMode);
        assert(newMode.start(&newDev) && newDev.configs == 1);
        oldMode.stop(&oldDev);
        assert(oldDev.closes == 1 && oldDev.isOpen(&other));
        assert(newDev.isOpen(&newMode) && !newDev.closes);
        oldDev.close(&other);
        assert(oldDev.opens == oldDev.closes);
        assert(newMode.willTerminate(&newDev, 0));
        newMode.stop(&newDev);
        assert(newDev.opens == 1 && newDev.closes == 1);
    }
}

int main() {
    SInt32 score = 0;
    X870EthernetMode mode;
    assert(!mode.probe(nullptr, &score));
    for (unsigned n=0; n<11; ++n) {
        IOUSBHostDevice dev;
        assert(mode.probe(&dev, &score) == &mode);
        switch (n) {
            case 0: break;
            case 1: dev.available = false; break;
            case 2: dev.configured = 1; break;
            case 3: dev.d.first[12] ^= 1; break;
            case 4: dev.d.data[13] ^= 1; break;
            case 5: dev.invalid = true; break;
            case 6: dev.rc = -1; break;
            case 7: dev.removeDuringSet = true; break;
            case 8: dev.d.dev[12] ^= 1; break;
            case 9: dev.d.first[7] = dev.d.data[7] = 0x80; break;
            case 10: dev.configured = 2; break;
        }
        assert(mode.start(&dev) == (n == 0 || n == 9));
        assert(dev.configs == (n == 0 || n == 6 || n == 7 || n == 9 ? 1u : 0u));
        assert(dev.isOpen(&mode) == (n == 0 || n == 9));
        // Existing vendor and ECM selections stay intact. A successful
        // selector start publishes the two-interface ECM configuration.
        if (n == 0 || n == 9 || n == 10) assert(dev.getConfigurationDescriptor() == dev.d.data);
        if (n == 2) assert(dev.getConfigurationDescriptor() == dev.d.first);
        if (n == 6) assert(!dev.getConfigurationDescriptor());
        assert(mode.willTerminate(&dev, 0));
        // USB termination can wait for clients before stop ever runs.
        assert(!dev.owner && dev.opens == dev.closes);
        const auto closes = dev.closes;
        mode.stop(&dev);
        assert(dev.closes == closes);
        assert(!dev.owner && dev.opens == dev.closes);
    }
    X870HubReadback hub;
    IOUSBHostDevice dev;
    dev.d.dev[13] = 0;
    assert(mode.probe(&dev, &score) == nullptr && !dev.opens);
    assert(!hub.probe(&dev, &score) && dev.where.released && !dev.opens && !dev.configs);
    X870PCIReadback pci;
    IOPCIDevice host;
    assert(!pci.probe(&host, &score) && host.reads == 2 && !host.opens);
    host.id = 0xffffffff;
    assert(!pci.probe(&host, &score) && host.reads == 3 && !host.opens);
    assert(logs.find("status-command=0x00000406") != std::string::npos);
    assert(logs.find("location=0x12340000") != std::string::npos);
    assert(logs.find("ecm-selected") != std::string::npos);
    assert(logs.find("config-failed status=0xffffffff") != std::string::npos);
    X870HostReadback witness;
    assert(!witness.probe(nullptr, &score));
    for (int i = 0; i < 7; ++i) {
        IOPCIDevice parent, ancestor;
        IOService controller, port;
        IOUSBHostDevice adapter;
        adapter.parent = &port;
        port.parent = &controller;
        controller.parent = &parent;
        // The first PCI function ends the search even if it does not match.
        parent.parent = &ancestor;
        controller.asmedia = i == 0;
        controller.xhcipci = i != 2;
        if (i == 3) parent.id = 0x24251b21;
        if (i == 4) parent.inactive = true;
        if (i == 5) adapter.invalid = true;
        if (i == 6) controller.parent = nullptr;
        const size_t before = logs.size();
        assert(!witness.probe(&adapter, &score));
        assert(controller.released == (i != 5));
        assert(port.released == (i != 5));
        assert(parent.released == (i != 5 && i != 6));
        assert(parent.reads == (i < 2 ? 2u : i == 3 ? 1u : 0u));
        assert(!parent.parentLookups && !ancestor.released && !ancestor.reads);
        assert(!adapter.opens && !port.opens && !controller.opens && !parent.opens);
        if (i < 2) {
            const auto expected = i == 0 ? "asmedia=1 xhcipci=1" : "asmedia=0 xhcipci=1";
            assert(logs.substr(before).find(expected) != std::string::npos);
            assert(logs.substr(before).find("device=8153") != std::string::npos);
        } else {
            assert(logs.size() == before);
        }
    }
    {
        IOService layers[28];
        for (unsigned i=0; i<27; ++i) layers[i].parent = layers+i+1;
        assert(!witness.probe(&layers[0], &score));
        for (unsigned i=0; i<28; ++i) {
            assert(layers[i].released == (i && i <= 24));
            assert(layers[i].parentLookups == (i < 24 ? 1u : 0u));
        }
    }
    // Parent 24 can identify the host. Never fetch parent 25.
    for (unsigned depth=23; depth<=25; ++depth) {
        IOService layers[25];
        IOPCIDevice endpoint;
        for (unsigned i=1; i<depth; ++i) layers[i-1].parent = &layers[i];
        layers[depth-1].xhcipci = true;
        layers[depth-1].parent = &endpoint;
        const size_t before = logs.size();
        assert(!witness.probe(&layers[0], &score));
        const bool seen = depth <= 24;
        assert(endpoint.reads == (seen ? 2u : 0u));
        assert(endpoint.released == seen && !endpoint.parentLookups);
        assert((logs.find("X870Dock host", before) != std::string::npos) == seen);
        for (unsigned i=0; i<depth; ++i) {
            assert(layers[i].released == (i != 0));
            assert(layers[i].parentLookups == (i < 24 ? 1u : 0u));
        }
    }
    {
        IOPCIDevice pciDev;
        IOService controller;
        IOUSBHostDevice via;
        via.parent = &controller;
        controller.parent = &pciDev;
        controller.xhcipci = true;
        assert(!hub.probe(&via, &score));
        assert(pciDev.released && controller.released && via.where.released);
        assert(logs.find("device=2822") != std::string::npos);
    }
    reconnect();
    std::puts("Service lifecycle passed");
}
