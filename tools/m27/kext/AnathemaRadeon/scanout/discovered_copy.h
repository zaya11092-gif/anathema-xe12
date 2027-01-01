// SPDX-License-Identifier: MIT
#pragma once
#include "mapped_copy.h"

namespace AnaSDMA {
// Runtime tokens, never PCI addresses or array indices. Two identical cards
// need distinct adapter cookies. A reset invalidates all prior observations.
struct ProbeOwner {
    uint64_t boot, adapter, resetEpoch;
    uint16_t vendor, device;
};
struct ProbeRecord {
    ProbeOwner owner;
    const uint8_t *bytes;
    size_t length;
};

inline Discovery currentDiscovery(const ProbeRecord &record, const ProbeOwner &now,
                                   const Space &active, rp_result &scratch)
{
    scratch.count=0;
    const ProbeOwner &old=record.owner;
    if (!old.boot || !old.adapter || !old.resetEpoch ||
        old.boot!=now.boot || old.adapter!=now.adapter || old.resetEpoch!=now.resetEpoch ||
        old.vendor!=now.vendor || old.device!=now.device || now.adapter!=active.adapter)
        return {};
    return discover(now.vendor,now.device,record.bytes,record.length,scratch);
}

// Capture the owner with the bytes and obtain the active owner independently.
// The caller guarantees stable, disjoint inputs and serializes reset and VM
// changes. Scratch is temporary. Only the return value describes a usable plan.
inline size_t planDiscovered(const ProbeRecord &record, const ProbeOwner &now,
                             rp_result &scratch, const AnaScanoutFrame &frame,
                             const Space &active, const Binding &src,
                             const Mapping *spans, size_t count,
                             const Binding &dst, const Head &head,
                             uint32_t *out, size_t capacity)
{
    const auto ip=currentDiscovery(record,now,active,scratch);
    return planMapped(ip,frame,active,src,spans,count,dst,head,out,capacity);
}
}
