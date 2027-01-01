/* SPDX-License-Identifier: MIT */
/* One translation unit per AMD writer. Only the copy into a local array is linked. */
#if SDMA_REV == 52
#include "sdma_v5_2.c"
#define COPY_OPS sdma_v5_2_buffer_funcs
#define REFERENCE reference_52
#elif SDMA_REV == 60
#include "sdma_v6_0.c"
#define COPY_OPS sdma_v6_0_buffer_funcs
#define REFERENCE reference_60
#else
#error "Select SDMA 5.2 or 6.0"
#endif

int REFERENCE(uint32_t *out, uint64_t src, uint64_t dst, uint32_t bytes)
{
    if (COPY_OPS.copy_num_dw != 7 || COPY_OPS.copy_max_bytes != (4u << 20) ||
        !bytes || bytes > COPY_OPS.copy_max_bytes)
        return 0;
    struct amdgpu_ib ib = { .ptr = out };
    COPY_OPS.emit_copy_buffer(&ib, src, dst, bytes, 0);
    return ib.length_dw == 7;
}
