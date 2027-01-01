// SPDX-License-Identifier: MIT
#pragma once
#include "scanout.h"

namespace AnaSDMA {
// A VM owner supplies immutable snapshots and canonical backing object IDs.
// The owner must keep mappings pinned and unchanged through fence completion.
struct Space {
    uint64_t adapter, vm, generation, end; // exclusive GPU VA ceiling
};
struct Binding {
    Space space;
    uint64_t backing;
    bool resident, readable, writable;
};
struct CopyRows { uint32_t first, count; }; // zero-based rows in the original picture
inline bool current(const Space &s, const Binding &b)
{
    return s.adapter && s.vm && s.generation && b.backing && b.resident &&
           s.adapter == b.space.adapter && s.vm == b.space.vm &&
           s.generation == b.space.generation && s.end == b.space.end;
}

namespace detail {
// A null command buffer runs the counting pass only. The public planner still
// requires an output buffer, even when a caller has already measured it.
inline size_t mappedWords(const Discovery &ip, AnaScanoutFrame f,
                          const Space &active, const Binding &src,
                          const Mapping *spans, size_t count,
                          const Binding &dst, Head head, CopyRows rows,
                          uint32_t *out, size_t capacity)
{
    if (!spans || !count || !compatible(ip,f,head) ||
        !rows.count || rows.first>=f.h || rows.count>f.h-rows.first ||
        !current(active,src) || !current(active,dst) || !src.readable ||
        !dst.writable || src.backing == dst.backing ||
        (f.mdOffset & 3) || (f.stride & 3)) return 0;
    const uint32_t row = f.w * 4; // compatible checked against 32-bit stride
    const Mapping d = head.storage;
    if (!valid({d.va,d.bytes,head.pitch},row,f.h) || d.va+d.bytes > active.end) return 0;
    uint64_t bytes = 0;
    bool contiguous = true;
    for (size_t i=0; i<count; ++i) {
        const Mapping m = spans[i];
        if (!m.va || !m.bytes || ((m.va | m.bytes) & 3) ||
            m.va >= active.end || m.bytes > active.end-m.va ||
            (m.va < d.va+d.bytes && d.va < m.va+m.bytes) ||
            m.bytes > UINT64_MAX-bytes) return 0;
        if (i && spans[i-1].va+spans[i-1].bytes != m.va) contiguous=false;
        bytes += m.bytes;
    }
    if (f.mdOffset > bytes || f.need > bytes-f.mdOffset) return 0;
    // Only narrow the local views after checking the entire picture and
    // every mapping. The original bounds cover both products and sums.
    if (rows.count!=f.h) {
        f.mdOffset+=uint64_t(rows.first)*f.stride;
        f.need=uint64_t(rows.count-1)*f.stride+row;
        f.h=head.height=rows.count;
        const uint64_t skip=uint64_t(rows.first)*head.pitch;
        head.storage.va+=skip;
        head.storage.bytes-=skip;
    }
    const bool flat = f.stride == row && head.pitch == row;
    const uint32_t lines = flat ? 1 : f.h;
    // After validating the whole descriptor, measure consecutive VA spans
    // as one range. Padding on either side starts a new packet per row.
    if (contiguous) {
        if (!out) return linearWords(flat ? f.need : row,lines,capacity);
        return planScanout(ip,f,{spans[0].va,bytes},head,out,capacity);
    }

    // Count first so even a short final packet buffer leaves out untouched.
    if (lines > capacity / words) return 0;
    size_t used = 0;
    for (unsigned pass=0; pass<(out ? 2u : 1u); ++pass) {
        used = 0;
        size_t i = 0;
        Mapping m = spans[0];
        uint64_t offset = f.mdOffset;
        for (uint32_t y=0; y<lines; ++y) {
            uint64_t left = flat ? f.need : row;
            uint64_t target = head.storage.va + uint64_t(y)*head.pitch;
            while (left) {
                while (offset >= m.bytes) {
                    offset -= m.bytes;
                    m = spans[++i]; // descriptor coverage proved above
                }
                // Stop at every VA gap. Keep this run across packet and row
                // boundaries so each span is visited at most once per pass.
                while (i+1<count && m.va+m.bytes==spans[i+1].va)
                    m.bytes += spans[++i].bytes;
                const uint64_t room = m.bytes-offset;
                const uint64_t n = left < room ? left : room;
                const uint32_t chunk = uint32_t(n < limit ? n : limit);
                if (capacity-used < words) return 0;
                // Both mappings were checked above. This chunk fits the
                // current run and cannot extend into row padding.
                if (pass) writeLinearPacket(out+used,m.va+offset,target,chunk);
                used += words;
                offset += chunk;
                target += chunk;
                left -= chunk;
            }
            if (y+1 < lines) offset += f.stride-row;
        }
    }
    return used;
}
}

// Source spans describe consecutive descriptor bytes in logical order.
// GPU VAs can be disjoint. The head has one contiguous writable mapping.
// Never derive a GPU address from an IOSurface physical address or PCI BAR.
// Inputs must be stable and disjoint from out. No allocation or submission.
inline size_t planMapped(const Discovery &ip, const AnaScanoutFrame &f,
                         const Space &active, const Binding &src,
                         const Mapping *spans, size_t count,
                         const Binding &dst, const Head &head,
                         uint32_t *out, size_t capacity)
{
    if (!out) return 0;
    return detail::mappedWords(ip,f,active,src,spans,count,dst,head,{0,f.h},out,capacity);
}
}
