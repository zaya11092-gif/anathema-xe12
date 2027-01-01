// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
extern "C" {
#include "../lkpi/xkpi_fbguard.h"
}

namespace AnaSDMA {
// The console reservation begins at gop_addr. Its first pixel may be later.
// Take the offset from the same console observation. gop_size cannot recover it.
struct ApuConsole {
    uint64_t offset, width, height, rowBytes, depth;
};

struct ApuPicture {
    uint64_t offset, bytes; // first pixel relative to VRAM zero, full pitched picture
    uint64_t reserveEnd;    // exclusive end of the guard's page-rounded prefix
    unsigned pipe;
};

// Host-side cross-check for a single linear ARGB8888 plane. The caller must
// independently establish ownership, direct routing, layout and stability.
// No GPU mapping or permission to use the picture follows from a match.
inline bool matchApuConsole(const xkpi_fbguard_in &in, const ApuConsole &c, ApuPicture &out)
{
    out = {};
    if (!in.aper_base || !in.bar0_base || !in.bar0_size || !in.gop_addr ||
        c.width > UINT32_MAX || c.height > UINT32_MAX || c.rowBytes > UINT32_MAX ||
        !c.width || !c.height || c.depth != 32 || c.width*4 > c.rowBytes ||
        ((c.rowBytes | c.offset | in.gop_addr | in.fb_base_mc | in.aper_base | in.bar0_base) & 3))
        return false;
    const uint64_t bytes = c.rowBytes*c.height;
    if (c.offset > in.gop_size || bytes > in.gop_size-c.offset) return false;

    // The APU carve-out and the PCI aperture are separate CPU ranges.
    const bool overlap = in.aper_base <= in.bar0_base
        ? in.bar0_base-in.aper_base < in.vram_size : in.aper_base-in.bar0_base < in.bar0_size;
    if (overlap) return false;
    xkpi_fbguard_out plan{};
    if (!xkpi_fbguard_plan(&in,&plan) || !plan.gop_counted || plan.scanning != 1) return false;

    // The guard has proved a full fit in one of the two windows.
    const bool carve = in.gop_addr >= in.aper_base && in.gop_addr-in.aper_base < in.vram_size;
    const uint64_t start = in.gop_addr - (carve ? in.aper_base : in.bar0_base);
    if (start >= in.vram_size || in.gop_size > in.vram_size-start) return false;
    const uint64_t pixel = start+c.offset;
    unsigned pipe = XKPI_FBGUARD_PIPES;
    for (unsigned i=0; i<XKPI_FBGUARD_PIPES; ++i) {
        const xkpi_pipe &p = in.pipe[i];
        if (p.hubp_blank == 1 && !p.otg_enabled) continue;
        // As in AnathemaFB/adisp.cpp, linear rows are whole groups of 64
        // pixels. Firmware can leave pitch instead of pitch - 1. Keep the
        // original decoded pitch for the guard and its reservation.
        const uint32_t pitch = p.pitch & ~63u;
        if (p.hubp_blank || p.otg_enabled != 1 || p.format != 8 ||
            p.width != c.width || p.height != c.height || uint64_t(pitch)*4 != c.rowBytes ||
            p.addr < in.fb_base_mc || p.addr-in.fb_base_mc != pixel) return false;
        pipe = i;
    }
    if (pipe == XKPI_FBGUARD_PIPES) return false;
    out = {pixel,bytes,plan.reserve_end,pipe};
    return true;
}
}
