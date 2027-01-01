// SPDX-License-Identifier: MIT
#include "../../scanout/sdma.h"
#include "verify.h"
extern "C" int xtx_packet(uint32_t *out, uint64_t src, uint64_t dst) {
    using namespace AnaSDMA;
    static_assert(words==7 && XTX_BYTES+2*XTX_GUARD==XTX_SIZE, "test geometry");
    if (!src || !dst || (src|dst)%XTX_SIZE || src>UINT64_MAX-XTX_SIZE ||
        dst>UINT64_MAX-XTX_SIZE || src==dst || !out) return -1;
    Surface a{src+XTX_GUARD,XTX_BYTES,XTX_BYTES}, b{dst+XTX_GUARD,XTX_BYTES,XTX_BYTES};
    return copy32(Engine::V60,a,b,XTX_BYTES/4,1,out,words)==words ? 0 : -1;
}
