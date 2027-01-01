// SPDX-License-Identifier: MIT
#pragma once
#include "discovered_copy.h"

namespace AnaSDMA {
// One separate, GPU-readable indirect buffer in the same VM. Storage and the
// two reported alignments are in bytes. No allocation or submission here.
struct IndirectBuffer {
    Binding binding;
    Mapping storage;
    uint32_t startAlignment, sizeAlignment;
};

// Match xkg_ib_ok's limit on the complete command including any padding.
constexpr size_t ibWordLimit=0xfffff;

constexpr bool ibAlignment(uint32_t n) { return n>=4 && !(n&(n-1)); }
constexpr size_t paddedIBWords(size_t used, size_t unit) { return (used+unit-1)&~(unit-1); }

// Count the visible fragments in these rows before choosing command storage.
// Return bytes including padding, or zero on invalid input or excess size.
// No IB has been supplied yet. Revalidate all three bindings when planning.
inline uint32_t measureDiscoveredRows(const ProbeRecord &record, const ProbeOwner &now,
                                      rp_result &scratch, const AnaScanoutFrame &frame,
                                      const Space &active, const Binding &src,
                                      const Mapping *spans, size_t count,
                                      const Binding &dst, const Head &head, CopyRows rows,
                                      uint32_t sizeAlignment)
{
    scratch.count=0;
    if (!ibAlignment(sizeAlignment)) return 0;
    const size_t unit=sizeAlignment/4;
    const size_t room=ibWordLimit-ibWordLimit%unit;
    if (!room) return 0;
    const auto ip=currentDiscovery(record,now,active,scratch);
    const size_t used=detail::mappedWords(ip,frame,active,src,spans,count,dst,head,rows,nullptr,room);
    return uint32_t(paddedIBWords(used,unit)*4);
}

// Like planDiscovered, the caller keeps all inputs stable and disjoint from
// the output. Capacity is in dwords. Return the padded IB length in BYTES,
// or zero with the output untouched. The backing and host capacity both apply.
inline uint32_t planDiscoveredRows(const ProbeRecord &record, const ProbeOwner &now,
                                   rp_result &scratch, const AnaScanoutFrame &frame,
                                   const Space &active, const Binding &src,
                                   const Mapping *spans, size_t count,
                                   const Binding &dst, const Head &head, CopyRows rows,
                                   const IndirectBuffer &ib, uint32_t *out, size_t capacity)
{
    scratch.count=0;
    const Mapping m=ib.storage;
    if (!out || !spans || !count || !current(active,ib.binding) || !ib.binding.readable ||
        ib.binding.backing==src.backing || ib.binding.backing==dst.backing ||
        !ibAlignment(ib.startAlignment) || !ibAlignment(ib.sizeAlignment) ||
        !m.va || m.va%ib.startAlignment || !m.bytes || (m.bytes&3) ||
        m.va>=active.end || m.bytes>active.end-m.va) return 0;

    // Reserve complete mappings, even cropped rows and unused tails.
    const auto overlaps=[m](Mapping v) {
        return v.va<m.va ? m.va-v.va<v.bytes : v.va-m.va<m.bytes;
    };
    if (overlaps(head.storage)) return 0;
    for (size_t i=0;i<count;++i) if (overlaps(spans[i])) return 0;

    // Round available space down before emitting packets. The final NOPs
    // must fit even when the last seven-word packet just fits on its own.
    const size_t unit=ib.sizeAlignment/4;
    size_t room=capacity<ibWordLimit ? capacity : ibWordLimit;
    if (room>m.bytes/4) room=size_t(m.bytes/4);
    room-=room%unit;
    if (!room) return 0;
    const auto ip=currentDiscovery(record,now,active,scratch);
    const size_t used=detail::mappedWords(ip,frame,active,src,spans,count,dst,head,rows,out,room);
    if (!used) return 0;
    const size_t padded=paddedIBWords(used,unit); // at most room
    for (size_t i=used;i<padded;++i) out[i]=0; // SDMA NOP
    return uint32_t(padded*4);
}

inline uint32_t measureDiscoveredIB(const ProbeRecord &record, const ProbeOwner &now,
                                    rp_result &scratch, const AnaScanoutFrame &frame,
                                    const Space &active, const Binding &src,
                                    const Mapping *spans, size_t count,
                                    const Binding &dst, const Head &head, uint32_t sizeAlignment)
{
    return measureDiscoveredRows(record,now,scratch,frame,active,src,spans,count,dst,head,
                                 {0,frame.h},sizeAlignment);
}

inline uint32_t planDiscoveredIB(const ProbeRecord &record, const ProbeOwner &now,
                                 rp_result &scratch, const AnaScanoutFrame &frame,
                                 const Space &active, const Binding &src,
                                 const Mapping *spans, size_t count,
                                 const Binding &dst, const Head &head,
                                 const IndirectBuffer &ib, uint32_t *out, size_t capacity)
{
    return planDiscoveredRows(record,now,scratch,frame,active,src,spans,count,dst,head,
                              {0,frame.h},ib,out,capacity);
}
}
