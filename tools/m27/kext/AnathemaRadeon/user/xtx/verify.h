// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
enum { XTX_GUARD=4096, XTX_SIZE=65536, XTX_BYTES=57344 };
static inline uint8_t expect_byte(uint32_t i,uint32_t seed) {
    uint32_t x=i+seed;
    x ^= x >> 16;
    x*=0x7923ab5bU;
    return (uint8_t)((x >> 24) ^ (x >> 9) ^ x);
}
static inline void xtx_seed(uint8_t *src,uint8_t *dst,uint32_t seed) {
    for(unsigned i=0;i<XTX_SIZE;i++) { src[i]=expect_byte(i,seed); dst[i]=src[i]^255; }
}
static inline int xtx_check(const volatile uint8_t *src,const volatile uint8_t *dst,uint32_t seed,int copied) {
    for (unsigned i=0;i<XTX_SIZE;i++) {
        uint8_t b=expect_byte(i,seed);
        int payload=copied && i>=XTX_GUARD && i<XTX_SIZE-XTX_GUARD;
        uint8_t want=payload ? b : (uint8_t)(b^255);
        if(src[i]!=b || dst[i]!=want) return 1;
    }
    return 0;
}
static inline int xtx_verify(const uint8_t *src,const uint8_t *dst,uint32_t seed) {
    return xtx_check(src,dst,seed,1);
}
