/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../lkpi/xkpi_fbguard.h"
#include "../xkpi_guard_read.h"
#include "../xkpi_chip.h"

static const struct xkpi_guard_regs regs = {
    .pipe = {{0,1,2,3,4,5,6,7}, {8,9,10,11,12,13,14,15},
             {16,17,18,19,20,21,22,23}, {24,25,26,27,28,29,30,31}}
};
static const struct xkpi_guard_regs *gr = &regs;
static const uint32_t dcn_base = 16, mmio_len = 4*(16+32);
static uint32_t values[32], fail_at = UINT32_MAX;

static unsigned start_reads;

static int rd(uint32_t index, uint32_t *value)
{
    assert(index >= dcn_base && index < mmio_len/4);
    if ((index-dcn_base)%8==7) start_reads |= 1u<<((index-dcn_base)/8);
    *value = values[index-dcn_base];
    return index != fail_at;
}
#include "read_pipes.inc"

int main(void)
{
    struct xkpi_pipe pipe[XKPI_FBGUARD_PIPES];
    for (unsigned i=0; i<4; ++i) {
        uint32_t *r = &values[8*i];
        r[0]=0x100+i;
        r[1]=0x220+i;
        r[2]=((1080+i)<<16) | (1920+i);
        r[3]=2047+i;
        r[4]=0x400000+i*4096;
        r[5]=0x8000+i;
        r[6]=0x301+i;
    }
    assert(read_pipes(pipe));
    for (unsigned i=0; i<4; ++i) {
        assert(pipe[i].hubp_blank==(int)(i&1) && pipe[i].otg_enabled==(int)(1-(i&1)));
        assert(pipe[i].format==32+i && pipe[i].pitch==2048+i);
        assert(pipe[i].width==1920+i && pipe[i].height==1080+i);
        assert(pipe[i].addr==(((uint64_t)(0x8000+i)<<32) | (0x400000+i*4096)));
    }
    for (unsigned i=0; i<XKPI_FBGUARD_PIPES; ++i) {
        uint32_t *r = &values[8*i];
        r[7]=UINT32_MAX;
        fail_at=dcn_base+gr->pipe[i].start;
        start_reads=0;
        // A blank or disabled pipe has no primary origin to check.
        r[0]=1; r[6]=1;
        assert(read_pipes(pipe));
        r[0]=0; r[6]=0;
        assert(read_pipes(pipe));
        assert(!(start_reads & (1u<<i)));
        r[6]=1;
        fail_at=UINT32_MAX;
        assert(!read_pipes(pipe));
        for (unsigned bit=0; bit<32; ++bit) {
            r[7]=1u<<bit;
            assert(read_pipes(pipe)==(bit%16>=14));
        }
        r[7]=0;
        assert(read_pipes(pipe));
    }
    struct xkpi_guard_regs outside=regs;
    outside.pipe[3].addr_hi=mmio_len/4-dcn_base;
    gr=&outside;
    assert(!read_pipes(pipe));
    outside=regs;
    outside.pipe[3].viewport=mmio_len/4-dcn_base;
    assert(!read_pipes(pipe));
    outside=regs;
    outside.pipe[3].start=mmio_len/4-dcn_base;
    assert(!read_pipes(pipe));
    gr=&regs;
    // Fail the transport even though the data looks like a successful read.
    for (fail_at=dcn_base; fail_at<mmio_len/4; ++fail_at)
        assert(!read_pipes(pipe));
    fail_at=UINT32_MAX;
    assert(read_pipes(pipe));
    for (unsigned i=0; i<XKPI_FBGUARD_PIPES; ++i) {
        values[gr->pipe[i].cntl] = UINT32_MAX;
        assert(!read_pipes(pipe));
        values[gr->pipe[i].cntl] = 0;
        values[gr->pipe[i].otg] = UINT32_MAX;
        assert(!read_pipes(pipe));
        values[gr->pipe[i].otg] = 1;
        assert(read_pipes(pipe) && pipe[i].otg_enabled);
    }
}
