// SPDX-License-Identifier: MIT
// Exercise the real XNU console conversion and VRAM guard with synthetic values.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <strings.h>
extern "C" {
#include "../xb/xb.h"
}
#include "../scanout/apu_console.h"

// Only field values matter here. This does not model the platform ABI.
struct PE_Video {
    uint64_t v_baseAddr, v_rowBytes, v_width, v_height, v_depth, v_offset, v_length;
};
static PE_Video picture;
static unsigned observations;
static int consoleStatus;
static int PE_current_console(PE_Video *v) { ++observations; *v = picture; return consoleStatus; }
uint64_t xb_vtophys(const void *) { assert(false); return 0; }

#include "boot_console.inc"

// A reservation may protect several possible pictures. Check the exact one.
static void apuConsole()
{
    using namespace AnaSDMA;
    constexpr uint64_t mib = 1ULL << 20;
    for (bool bar : {false,true}) for (unsigned i=0; i<XKPI_FBGUARD_PIPES; ++i) {
        xkpi_fbguard_in in{};
        in.vram_size = 512*mib;
        in.bar0_base = 8ULL << 30;
        in.bar0_size = 256*mib;
        in.aper_base = 32ULL << 30;
        in.fb_base_mc = 512ULL << 30;
        for (auto &p : in.pipe) p.hubp_blank = 1;
        const uint64_t base = bar ? in.bar0_base : in.aper_base;
        // Flags on the console base, a page before the first pixel, padded rows
        // and an allocation larger than the picture.
        picture = {base+8*mib+1,4608,1024,768,32,4096,4*mib};
        ApuConsole c{};
        auto observe = [&] {
            xb_boot_snapshot s{};
            observations = 0;
            assert(xb_boot_console(&s)==0 && observations==1);
            in.gop_addr = s.phys;
            in.gop_size = s.size;
            c = {s.offset,s.width,s.height,s.rowbytes,s.depth};
        };
        observe();
        assert(c.offset==4096);
        const uint64_t offset = 8*mib+c.offset, addr = in.fb_base_mc+offset;
        auto &p = in.pipe[i];
        p = xkpi_fbguard_decode(i<<4,8,768<<16|1024,1151,uint32_t(addr),uint32_t(addr>>32),1);
        ApuPicture found{};
        assert(matchApuConsole(in,c,found) && found.pipe==i && found.offset==offset);
        assert(found.bytes==4608*768 && found.reserveEnd==offset+4*mib);
        const auto expected = found;
        const auto original = in;
        const auto console = c;
        auto refuse = [&] {
            found = {1,2,3,4};
            assert(!matchApuConsole(in,c,found));
            assert(!found.offset && !found.bytes && !found.reserveEnd && !found.pipe);
            in = original;
            c = console;
        };
        auto sameReservation = [&] {
            xkpi_fbguard_out plan{};
            assert(xkpi_fbguard_plan(&in,&plan) && plan.gop_counted && plan.scanning==1);
            assert(plan.reserve_end==expected.reserveEnd);
            refuse();
        };
        // High bits must survive the bridge. Truncating either value would match.
        for (auto field : {&picture.v_width,&picture.v_depth}) {
            *field += 1ULL<<32;
            observe();
            sameReservation();
            *field -= 1ULL<<32;
        }
        // Exercise oversized dimensions with the original, valid reservation.
        for (auto field : {&c.width,&c.height,&c.rowBytes,&c.depth}) {
            *field += 1ULL<<62;
            sameReservation();
        }
        // Same six legacy values, same reservation, different first pixel.
        picture.v_length += picture.v_offset;
        picture.v_offset = 0;
        observe();
        assert(in.gop_addr==original.gop_addr && in.gop_size==original.gop_size && !c.offset);
        assert(c.width==console.width && c.height==console.height && c.rowBytes==console.rowBytes && c.depth==console.depth);
        sameReservation();
        p.addr -= c.offset;
        sameReservation();
        p.addr += 4096;
        sameReservation();
        p.addr = 0x20000000;
        sameReservation();
        p.pitch = 1024;
        sameReservation();
        p.format = 9;
        sameReservation();
        p.width--;
        sameReservation();
        p.height--;
        sameReservation();
        auto &other = in.pipe[(i+1)%XKPI_FBGUARD_PIPES];
        other.hubp_blank = 0;
        sameReservation();
        other.otg_enabled = 1;
        sameReservation();
        other = p;
        refuse();
        p.hubp_blank = 1;
        refuse();
        in.aper_base = in.bar0_base;
        refuse();
        in.gop_size = c.offset+expected.bytes-1;
        refuse();
        in.gop_addr = base+in.bar0_size;
        refuse();
        c.offset -= 4;
        sameReservation();
        c.depth = 24;
        refuse();
        c.rowBytes--;
        refuse();
        in.fb_base_mc++;
        p.addr++;
        refuse();
        c.offset = UINT64_MAX-3;
        refuse();

        // Compare the first pixel separately from the rounded end, including
        // the common zero-offset console and a prefix smaller than a page.
        for (uint64_t prefix : {0u,128u}) {
            picture.v_offset = prefix;
            picture.v_length = 0;
            observe();
            assert(c.offset==prefix);
            p.addr = in.fb_base_mc+8*mib+prefix;
            assert(matchApuConsole(in,c,found) && found.offset==8*mib+prefix);
            assert(found.reserveEnd==8*mib+expected.bytes+(prefix ? 4096 : 0));
        }
        in = original;
        c = console;
        // Adjacent windows fit in either order. Overlap makes the map ambiguous.
        if (bar) {
            in.aper_base = in.bar0_base-in.vram_size;
            assert(matchApuConsole(in,c,found));
            in.aper_base += 4096;
        } else {
            in.bar0_base = in.aper_base-in.bar0_size;
            assert(matchApuConsole(in,c,found));
            in.bar0_size += 4096;
        }
        refuse();
    }
    picture = {};
}

int main()
{
    apuConsole();
    constexpr uint64_t mib = 1ULL << 20, base = 0x900000000ULL;
    xkpi_fbguard_in in{};
    xkpi_fbguard_out out{};
    in.vram_size = 512 * mib;
    in.bar0_base = base;
    in.bar0_size = 256 * mib;
    uint32_t width, height, row, depth;
    auto read = [&] {
        xb_boot_snapshot s{1,2,3,4,5,6,7};
        observations = 0;
        int r = xb_boot_console(&s);
        assert(observations==1);
        observations = 0;
        in.gop_addr = 1;
        in.gop_size = 2;
        width = 3;
        height = 4;
        row = 5;
        depth = 6;
        assert(xb_boot_fb(&in.gop_addr, &in.gop_size, &width, &height, &row, &depth)==r);
        assert(observations==1);
        if (r==0) {
            assert(in.gop_addr==s.phys && in.gop_size==s.size && s.offset==picture.v_offset);
            assert(s.width==picture.v_width && s.height==picture.v_height);
            assert(s.rowbytes==picture.v_rowBytes && s.depth==picture.v_depth);
            assert(width==uint32_t(s.width) && height==uint32_t(s.height));
            assert(row==uint32_t(s.rowbytes) && depth==uint32_t(s.depth));
        } else {
            assert(!s.phys && !s.size && !s.offset && !s.width && !s.height && !s.rowbytes && !s.depth);
            assert(in.gop_addr==1 && in.gop_size==2 && width==3 && height==4 && row==5 && depth==6);
        }
        return r;
    };
    assert(read() == -1);
    // The firmware changed to a padded 1080p mode. No lit pipe supplies a second bound.
    picture = {base + 1, 8192, 1920, 1080, 32, 4096, 3 * mib};
    consoleStatus = -1;
    assert(read()==-1); // a valid-looking picture from a failed call
    consoleStatus = 0;
    const uint64_t frame = 8192 * 1080;
    for (uint64_t length : {3 * mib, uint64_t(0), frame, 16 * mib}) {
        picture.v_length = length;
        assert(read() == 0 && in.gop_addr == base);
        assert(width == 1920 && height == 1080 && row == 8192 && depth == 32);
        assert(in.gop_size == 4096 + (length == 16 * mib ? 16 * mib : frame));
        assert(xkpi_fbguard_plan(&in, &out) && out.gop_counted && !out.scanning);
        assert(out.reserve_end == in.gop_size);
    }
    // The old length fits here but the new picture crosses BAR0.
    picture.v_length = 3 * mib;
    picture.v_baseAddr = base + in.bar0_size - 4 * mib;
    assert(read() == 0 && !xkpi_fbguard_plan(&in, &out));

    // Firmware reports through the last visible pixel, omitting 512 bytes
    // of padding. A short prefix moves the full last row onto another page.
    picture.v_baseAddr = base;
    picture.v_offset = 128;
    picture.v_length = frame - (8192 - 1920 * 4);
    assert(read() == 0 && in.gop_addr == base && in.gop_size == frame + 128);
    assert(xkpi_fbguard_plan(&in, &out) && out.gop_counted && out.reserve_end == frame + 4096);
    // At the far edge the visible bytes fit, but the trailing padding does not.
    picture.v_baseAddr = base + in.bar0_size - frame;
    assert(read() == 0 && !xkpi_fbguard_plan(&in, &out));
    picture.v_offset = 0;
    assert(read() == 0 && in.gop_size == frame);
    assert(xkpi_fbguard_plan(&in, &out) && out.gop_counted && out.reserve_end == in.bar0_size);

    // A console with an unrepresentable span is different from a missing console.
    picture.v_baseAddr = base;
    picture.v_offset = UINT64_MAX - frame + 1;
    assert(read() == XB_BOOT_FB_INVALID);
    picture.v_offset = 1;
    picture.v_length = UINT64_MAX;
    assert(read() == XB_BOOT_FB_INVALID);
    picture.v_offset = 0;
    picture.v_length = 0;
    picture.v_rowBytes = 1ULL << 63;
    assert(read() == XB_BOOT_FB_INVALID);
    // Only the base has flag bits. Preserve the full offset even for a
    // console the narrower pixel matcher would decline.
    picture = {base+3,320,64,32,32,(1ULL<<32)+3,0};
    assert(read()==0 && in.gop_addr==base && in.gop_size==picture.v_offset+320*32);
    for (auto field : {&picture.v_width,&picture.v_height,&picture.v_rowBytes,&picture.v_depth}) {
        *field += 1ULL<<32;
        assert(read()==0);
        *field -= 1ULL<<32;
    }
    puts("Radeon boot console span passed");
}
