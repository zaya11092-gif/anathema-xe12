// host test for cppc.h: clang++ -std=gnu++17 -o /tmp/t test.cpp && /tmp/t
#include "cppc.h"
#include "hwp.h"
#include <assert.h>
#include <initializer_list>
#include <stdio.h>

int main() {
    // capabilities of a Ryzen AI 7 350: its best Zen 5 core and a Zen 5c core
    assert(cppcRequest(0xd04d1818) == 0x800018d0);
    assert(cppcRequest(0x874d1818) == 0x80001887);
    // minimum is the lowest nonlinear level, not the lowest
    assert(cppcRequest(0xff64280a) == 0x800028ff);

    assert(!cppcRequest(0));            // no register behind the bit
    assert(!cppcRequest(0xffffffff - 0xff));    // no lowest level
    assert(!cppcRequest(0x404d1818));   // highest below nominal
    assert(!cppcRequest(0xd0104018));   // nominal below nonlinear
    assert(!cppcRequest(0xd04d1018));   // nonlinear below lowest

    // never above the firmware's highest level, never below its lowest
    for (uint32_t cap = 0; cap < 0xfff00000; cap += 0x000f1357) {
        uint32_t r = cppcRequest(cap);
        assert(!r || ((r & 0xff) == cap >> 24 && (r >> 8 & 0xff) >= (cap & 0xff) && (r >> 8 & 0xff) <= (r & 0xff) && !(r >> 16 & 0xff)));
    }
    puts("cppc: ok");

    // Intel: made-up capabilities in the shape of a performance and an efficiency core of one Alder Lake-U
    assert(hwpRequest(0x010f1b3d, 0x40) == 0x40003d01);
    assert(hwpRequest(0x01091224, 0x40) == 0x40002401);
    assert(hwpRequest(0x010f1b3d, 0) == 0x00003d01 && hwpRequest(0x010f1b3d, 0x1ff) == 0xff003d01);
    assert(!hwpRequest(0, 0x40) && !hwpRequest(0x000f1b3d, 0x40));      // no register behind the bit; no lowest level
    assert(!hwpRequest(0x010f3d1b, 0x40) && !hwpRequest(0x200f1b3d, 0x40));
    for (uint32_t cap = 0; cap < 0xfff00000; cap += 0x000f1357) {
        const uint32_t r = hwpRequest(cap, 0x80);
        assert(!r || ((r >> 8 & 0xff) == (cap & 0xff) && (r & 0xff) == cap >> 24 && (r >> 8 & 0xff) >= (r & 0xff) && !(r >> 16 & 0xff)));
    }
    assert(hwpOurs(0x906a4) && hwpOurs(0x906a3) && hwpOurs(0x90672) && hwpOurs(0x806c1) && hwpOurs(0xb06a2) && hwpOurs(0xb0671));
    // what Apple's kernel manages itself, another maker's family, and Gracemont alone
    for (uint32_t l : {0x306c3u, 0x506e3u, 0x806ecu, 0x906eau, 0xa0655u, 0x706e5u, 0xb60f00u, 0xb06e0u}) assert(!hwpOurs(l));
    puts("hwp: ok");
}
