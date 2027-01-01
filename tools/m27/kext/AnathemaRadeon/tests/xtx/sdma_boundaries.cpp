// SPDX-License-Identifier: MIT
// Offline SDMA encoder regression. Addresses are synthetic integers.
// Even the largest case stores only the packet words, never a framebuffer.
#ifdef NDEBUG
#error "This regression requires active assertions"
#endif
#include "../../scanout/sdma.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using AnaSDMA::Engine;
using AnaSDMA::Surface;
using AnaSDMA::copy32;

constexpr uint64_t packetBytes = 4ULL << 20;
constexpr uint32_t marker = 0xdecafbad;
constexpr uint32_t maxPitch = UINT32_MAX - 3u;
static unsigned accepted, rejected;

static uint64_t address(const uint32_t *p)
{
    return p[0] | (uint64_t(p[1]) << 32);
}

static void refuse(Engine engine, Surface src, Surface dst, uint32_t width,
                   uint32_t height, size_t capacity)
{
    std::vector<uint32_t> buf(capacity + 2, marker);
    assert(!copy32(engine, src, dst, width, height, buf.data() + 1, capacity));
    for (auto word : buf) assert(word == marker);
    ++rejected;
}

static void verify(Engine engine, uint32_t row, uint32_t height,
                   uint32_t srcPitch, uint32_t dstPitch)
{
    // Carry into the high address word at different places in the two spans.
    // The final row has no trailing padding in either allocation.
    const uint64_t gaps = height - 1;
    Surface src{(2ULL << 32) - packetBytes, gaps * srcPitch + row, srcPitch};
    Surface dst{(16ULL << 32) - 4, gaps * dstPitch + row, dstPitch};
    const uint64_t total = uint64_t(row) * height;
    const bool packed = srcPitch == row && dstPitch == row;
    const auto packets = [](uint64_t n) { return (n + packetBytes - 1) / packetBytes; };
    const size_t capacity = 7 * (packed ? packets(total) : height * packets(row));
    std::vector<uint32_t> buf(capacity + 2, marker);
    assert(copy32(engine, src, dst, row / 4, height, buf.data() + 1, capacity) == capacity);
    assert(buf.front() == marker && buf.back() == marker);

    // Decode the stream into a logical visible-byte cursor independent of pitch.
    uint64_t done = 0;
    for (size_t i = 1; i <= capacity; i += 7) {
        const auto *p = &buf[i];
        const uint64_t n = uint64_t(p[1]) + 1;
        const uint64_t y = done / row, x = done % row;
        assert(y < height && p[0] == 1 && p[2] == 0);
        assert(n == std::min(packetBytes, packed ? total - done : row - x));
        assert(address(p + 3) == src.va + y * srcPitch + x);
        assert(address(p + 5) == dst.va + y * dstPitch + x);
        done += n;
    }
    assert(done == total);
    ++accepted;

    refuse(engine, src, dst, row / 4, height, capacity - 1);
    Surface shortSrc = src, shortDst = dst;
    --shortSrc.bytes;
    --shortDst.bytes;
    refuse(engine, shortSrc, dst, row / 4, height, capacity);
    refuse(engine, src, shortDst, row / 4, height, capacity);
}

int main()
{
    for (Engine engine : {Engine::V52, Engine::V60}) {
        for (uint32_t split : {4u << 20, 8u << 20}) {
            for (uint32_t row : {split - 4, split, split + 4}) {
                verify(engine, row, 3, row, row);
                verify(engine, row, 3, row, row + 4);
                verify(engine, row, 3, row + 12, row);
                verify(engine, row, 3, row + 12, row + 28);
            }
        }
        verify(engine, maxPitch, 3, maxPitch, maxPitch); // packed transfer > 4 GiB
        verify(engine, 4, 3, maxPitch, maxPitch - 16);   // strides carry across 4 GiB

        // A naive 32-bit width multiplication would wrap this to one pixel.
        Surface a{0x1000, 4, 4}, b{0x2000, 4, 4};
        refuse(engine, a, b, UINT32_MAX / 4 + 2, 1, 7);
        // Enough address space for all rows, far too few packet words.
        a = {0x1000, 4ULL * UINT32_MAX, 4};
        b = {1ULL << 40, 8ULL * UINT32_MAX, 8};
        refuse(engine, a, b, 1, UINT32_MAX, 14);
    }
    assert(accepted == 52 && rejected == 160);
    std::printf("SDMA host boundaries passed (%u plans, %u unchanged refusals)\n",
                accepted, rejected);
}
