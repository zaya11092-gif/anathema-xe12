// SPDX-License-Identifier: MIT
#pragma once
#include "apu_console.h"

namespace AnaSDMA {
// Host values, not offsets. Both controls are needed on every pipe, but
// the fifteen surface words belong only to the indicated primary.
struct ApuPrimary {
    enum Field {
        Hubp0, Hubp1, Hubp2, Hubp3, Otg0, Otg1, Otg2, Otg3,
        Config, Tiling, Control, Start, Size, Pitch, Addr, AddrHi,
        Earliest, EarliestHi, InUse, InUseHi, Flip, Vmid, Cursor, Count
    };
    unsigned pipe = XKPI_FBGUARD_PIPES;
    uint32_t present = 0; // set bit i only for a successful observation of word i
    uint32_t word[Count] = {};
};

// Cross-check one complete observation against the console and the guard.
// The caller establishes the adapter, DCN layout, unscaled single-plane
// route and lifetime independently. No register access or mapping here.
inline bool matchApuPrimary(const xkpi_fbguard_in &guard, const ApuConsole &console,
                            const ApuPrimary &s, ApuPicture &out)
{
    using P = ApuPrimary;
    static_assert(XKPI_FBGUARD_PIPES == 4 && P::Count < 32, "primary sample layout");
    out = {};
    if (s.pipe >= XKPI_FBGUARD_PIPES || s.present != (1u << P::Count)-1) return false;
    for (uint32_t word : s.word)
        if (word == UINT32_MAX) return false;

    const auto &w = s.word;
    const unsigned n = s.pipe;
    for (unsigned i=0; i<XKPI_FBGUARD_PIPES; ++i) {
        // Only the named pipe can be unblanked or have timing enabled.
        if ((w[P::Hubp0+i] & 1) != (i != n) || (w[P::Otg0+i] & 1) != (i == n)) return false;
    }
    if (((w[P::Hubp0+n] >> 4) & 15) != n) return false;
    // No rotation, mirror, swizzle, compression, viewport offset or cursor.
    if ((w[P::Config] & 0x700) || (w[P::Tiling] & 0x1f) || (w[P::Control] & 2) ||
        (w[P::Start] & 0x3fff3fff) || (w[P::Cursor] & 1)) return false;
    if ((w[P::Flip] & 0x100) || (w[P::Vmid] & 15)) return false;

    const xkpi_pipe p = xkpi_fbguard_decode(w[P::Hubp0+n], w[P::Config], w[P::Size], w[P::Pitch],
                                           w[P::Addr], w[P::AddrHi], w[P::Otg0+n]);
    auto sameAddress = [&](uint32_t lo, uint32_t hi) {
        return !(hi & 0xf0000000u) && (uint64_t(hi & 0xffff) << 32 | lo) == p.addr;
    };
    if (!sameAddress(w[P::Earliest],w[P::EarliestHi])) return false;
    // Cezanne firmware can leave both INUSE words zero before a flip.
    // Both reads are still required. Any reported value must agree.
    if ((w[P::InUse] || w[P::InUseHi]) && !sameAddress(w[P::InUse],w[P::InUseHi])) return false;

    // Do not combine an older reservation with a different pipe or picture.
    xkpi_fbguard_in observed = guard;
    observed.pipe[n] = p;
    return xkpi_fbguard_same(guard.pipe,observed.pipe) && matchApuConsole(guard,console,out);
}
}
