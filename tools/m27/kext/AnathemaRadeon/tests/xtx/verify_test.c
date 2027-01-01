// SPDX-License-Identifier: MIT
#undef NDEBUG
#include "verify.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint8_t src[XTX_SIZE],dst[XTX_SIZE];
int main(void) {
    const uint32_t seed=0x45220511;
    xtx_seed(src,dst,seed);
    assert(!xtx_check(src,dst,seed,0));
    src[12222]^=1;
    assert(xtx_check(src,dst,seed,0));
    src[12222]^=1;
    dst[23456]^=1;
    assert(xtx_check(src,dst,seed,0));
    dst[23456]^=1;
    assert(xtx_verify(src,dst,seed));
    for (unsigned i=0;i<XTX_SIZE;i++) assert(src[i]!=dst[i]);
    memcpy(src+XTX_GUARD,dst+XTX_GUARD,XTX_BYTES);
    assert(xtx_verify(src,dst,seed));
    xtx_seed(src,dst,seed);
    memcpy(dst+XTX_GUARD,src+XTX_GUARD,XTX_BYTES-1);
    assert(xtx_verify(src,dst,seed));
    memcpy(dst+XTX_GUARD,src+XTX_GUARD,XTX_BYTES);
    assert(!xtx_verify(src,dst,seed));
    assert(xtx_verify(src,dst,seed+1));
    unsigned edges[]={0,XTX_GUARD-1,XTX_GUARD,XTX_SIZE-XTX_GUARD-1,XTX_SIZE-XTX_GUARD,XTX_SIZE-1};
    for(unsigned i=0;i<sizeof edges/sizeof *edges;i++) {
        unsigned j=edges[i];
        src[j]^=1; assert(xtx_verify(src,dst,seed)); src[j]^=1;
        dst[j]^=1; assert(xtx_verify(src,dst,seed)); dst[j]^=1;
    }
    puts("Host readback verifier passed including guard edges, reverse, stale and short copies.");
}
