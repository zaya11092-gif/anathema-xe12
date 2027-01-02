// Intel's hardware P-states, HWP (Intel SDM volume 3, "Hardware-Controlled Performance States"; CPUID leaf 6 EAX bit 7), one set of registers per
// logical processor except for the enable bit, which is the package's and stays set until the next reset. Before it is set the other two fault.
// A hybrid processor's efficiency cores have limits of their own, so each processor's request is made from its own capabilities.
#pragma once
#include <stdint.h>

enum {
    kMsrHwpEnable = 0x770,         // bit 0
    kMsrHwpCap = 0x771,            // lowest 31:24, most efficient 23:16, guaranteed 15:8, highest 7:0
    kMsrHwpRequest = 0x774,        // energy preference 31:24, desired 23:16, maximum 15:8, minimum 7:0; the window and package bits above stay 0
};
enum : uint32_t { kLeaf6Hwp = 1u << 7, kLeaf6Epp = 1u << 10 };

// 0 is performance, 0xff is power saving, 0x80 what the processor starts with. Not measured yet: boot-arg anxhwp=N (1..255) sets another one
enum { kHwpEpp = 0x40 };

// The processors Apple's kernel has no power management for (the loader tells it they are Haswell and leaves XCPM out): 11th to 14th generation.
// On every other Intel processor XCPM may be at work on the same registers, so those are left alone. `leaf1`: CPUID leaf 1 EAX
static inline bool hwpOurs(uint32_t leaf1) {
    if ((leaf1 >> 8 & 0xf) != 6) return false;
    switch ((leaf1 >> 4 & 0xf) | (leaf1 >> 12 & 0xf0)) {
    case 0x8c: case 0x8d: case 0xa7:                       // Tiger Lake, Rocket Lake
    case 0x97: case 0x9a:                                  // Alder Lake
    case 0xb7: case 0xba: case 0xbf: return true;          // Raptor Lake
    }
    return false;
}

// The request for a processor with these capabilities: from its lowest to its highest level, the processor decides. 0 when they make no sense,
// as from a hypervisor that answers unknown registers with zeros.
static inline uint32_t hwpRequest(uint32_t cap, uint32_t epp) {
    const uint32_t lowest = cap >> 24, guaranteed = cap >> 8 & 0xff, highest = cap & 0xff;
    if (!lowest || guaranteed < lowest || highest < guaranteed) return 0;
    return (epp & 0xff) << 24 | highest << 8 | lowest;
}
