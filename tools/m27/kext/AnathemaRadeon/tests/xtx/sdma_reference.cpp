// SPDX-License-Identifier: MIT
// Compare ordinary 32-bit display copies with the pinned AMD writers, entirely on the CPU.
// Positions are invented integers. The only storage used is for the command words.
#ifdef NDEBUG
#error "This comparison requires active assertions"
#endif
#include "../../scanout/sdma.h"
#include "../../user/xtx/verify.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

extern "C" int reference_52(uint32_t *, uint64_t, uint64_t, uint32_t);
extern "C" int reference_60(uint32_t *, uint64_t, uint64_t, uint32_t);
extern "C" int xtx_packet(uint32_t *, uint64_t, uint64_t);

using namespace AnaSDMA;
static constexpr uint64_t left = 0x212340000ULL, right = 0x654320000ULL;
static_assert(limit == (4u << 20) && words == 7);

static bool matches(Engine engine, const uint32_t *got, uint64_t src, uint64_t dst, uint32_t bytes)
{
    auto emit = engine == Engine::V52 ? reference_52 : reference_60;
    uint32_t ref[16] = {};
    if (!emit(ref, src, dst, bytes)) {
        std::fprintf(stderr, "Unexpected AMD copy size or packet length\n");
        return false;
    }
    for (size_t i = 0; i < words; ++i) {
        if (got[i] == ref[i]) continue;
        std::fprintf(stderr, "Word %zu is %#x, AMD wrote %#x\n", i, got[i], ref[i]);
        return false;
    }
    return true;
}

static size_t compare(Engine engine, uint32_t width, uint32_t height, unsigned padding)
{
    const uint32_t row = width * 4;
    const uint32_t sp = row + ((padding & 1) ? 256 : 0);
    const uint32_t dp = row + ((padding & 2) ? 512 : 0);
    const uint64_t total = uint64_t(row) * height;
    Surface src{left, uint64_t(sp) * height, sp};
    Surface dst{right, uint64_t(dp) * height, dp};

    // All our rows fit in one packet. Only packed frames split at 4 MiB.
    const size_t packets = padding ? height : (total + limit - 1) / limit;
    std::vector<uint32_t> out(packets * words);
    const size_t count = copy32(engine, src, dst, width, height, out.data(), out.size());
    assert(count == out.size());
    uint64_t done = 0;
    for (size_t i = 0; i < packets; ++i) {
        const uint64_t a = left + (padding ? i * sp : done);
        const uint64_t b = right + (padding ? i * dp : done);
        const uint32_t n = padding ? row : std::min<uint64_t>(limit, total - done);
        if (!matches(engine, out.data() + i * words, a, b, n)) {
            std::fprintf(stderr, "SDMA %s mismatch for %ux%u, pitches %u/%u, packet %zu of %zu\n",
                         engine == Engine::V52 ? "5.2" : "6.0", width, height, sp, dp, i + 1, packets);
            std::abort();
        }
        done += n;
    }
    assert(done == total);
    return packets;
}

int main()
{
    const struct { uint32_t w, h; } sizes[] = {
        {1024, 768}, {1280, 800}, {1920, 1080}, {1920, 1200}, {2560, 1440}, {3840, 2160}
    };
    size_t packets = 0;
    for (Engine e : {Engine::V52, Engine::V60})
        for (auto size : sizes)
            for (unsigned pad = 0; pad < 4; ++pad)
                packets += compare(e, size.w, size.h, pad);

    uint32_t one[words] = {};
    const int rc = xtx_packet(one, left, right);
    assert(rc == 0);
    if (!matches(Engine::V60, one, left + XTX_GUARD, right + XTX_GUARD, XTX_BYTES)) {
        std::fprintf(stderr, "XTX client packet mismatch\n");
        return 1;
    }
    std::printf("CPU comparison with AMD SDMA 5.2 and 6.0 passed (%zu frame packets and one XTX client packet)\n", packets);
}
