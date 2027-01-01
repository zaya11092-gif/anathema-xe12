// SPDX-License-Identifier: MIT
// Reuse the mock DRM transport. Its NO_OP wait signals without copying.
// The C++ test adds a private APU pool and simulates delivery for both GPUs.
#include "transport.inc"

extern void deliver(const uint32_t *,const uint8_t *,uint8_t *,uint32_t);
static uint32_t seed;

static int inspect(int fd,unsigned long op,void *arg)
{
    int r=call(fd,op,arg);
    if (!r && op==DRM_IOCTL_AMDGPU_CS) {
        uint32_t ib[8];
        memcpy(ib,data[IB],sizeof ib);
        assert(!waited && submitted==1 && !xtx_check(data[SOURCE],data[DEST],seed,0));
        deliver(ib,data[SOURCE],data[DEST],seed);
    }
    return r;
}

void exercise_client(uint32_t pattern,int expect_success)
{
    struct transport t={7,inspect,map_mock,drop};
    created=mapped=released=submitted=waited=0;
    seed=pattern;
    test=NO_OP;
    const char *result=run_copy(&t,1,seed);
    if (expect_success) assert(!result);
    else assert(result && !strcmp(result,"readback, source, guard or packet mismatch"));
    assert(created==NOBJ && mapped==NOBJ && released==NOBJ && submitted==1 && waited==1);
}
