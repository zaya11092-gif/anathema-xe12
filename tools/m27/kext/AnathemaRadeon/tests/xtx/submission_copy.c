/* SPDX-License-Identifier: MIT */
/* CPU-only metadata-copy tests. The inputs are our own local C structures.
 * No command buffers are allocated, dereferenced, executed or submitted. */
#ifdef NDEBUG
#error "Assertions required"
#endif
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <amdgpu_drm.h>
#include "../../xkpi_gate.h"

static unsigned copies, fail_at, allocs, frees, passes, refusals;
static int no_memory;
static void *live;

static void *allocate(size_t bytes)
{
    assert(!live && allocs == frees);
    if (no_memory) return NULL;
    live = calloc(1, bytes);
    assert(live);
    ++allocs;
    return live;
}

static void release(void *addr)
{
    assert(live && live == addr);
    free(addr);
    live = NULL;
    ++frees;
}

static int xb_copyin(const void *src, void *dst, size_t len)
{
    assert(live);
    if (++copies == fail_at) return EFAULT;
    memcpy(dst, src, len);
    return 0;
}

#define kzalloc(n, flags) allocate(n)
#define kfree(addr) release(addr)
#define CTASSERT(e) _Static_assert(e, #e)
#ifndef IOCPARM_MAX
#define IOCPARM_MAX 8192
#endif
#include "submission.inc"

struct fixture {
    union drm_amdgpu_cs cs;
    uint64_t ptr[XKG_CHUNKS];
    struct drm_amdgpu_cs_chunk heads[XKG_CHUNKS];
    struct drm_amdgpu_cs_chunk_ib ib[XKG_CHUNKS];
    uint64_t fence;
};
enum { IB_WORDS = sizeof(struct drm_amdgpu_cs_chunk_ib) / 4 };

static void prepare(struct fixture *f, unsigned count)
{
    memset(f, 0, sizeof(*f));
    f->cs.in.ctx_id = 13;
    f->cs.in.bo_list_handle = 23;
    f->cs.in.num_chunks = count;
    f->cs.in.chunks = (uintptr_t)f->ptr;
    for (unsigned i = 0; i < XKG_CHUNKS; ++i) {
        f->ptr[i] = (uintptr_t)&f->heads[i];
        f->heads[i].chunk_id = AMDGPU_CHUNK_ID_IB;
        f->heads[i].length_dw = IB_WORDS;
        f->heads[i].chunk_data = (uintptr_t)&f->ib[i];
        f->ib[i].va_start = (UINT64_C(1) << 32) + i * UINT64_C(4096);
        f->ib[i].ib_bytes = 32 + 4*i;
        f->ib[i].ip_type = AMDGPU_HW_IP_DMA;
    }
    /* Non-IB data is left for a later consumer. No fence is requested. */
    f->heads[1].chunk_id = AMDGPU_CHUNK_ID_FENCE;
    f->heads[1].length_dw = sizeof(f->fence) / 4;
    f->heads[1].chunk_data = (uintptr_t)&f->fence;
}

static void check(struct fixture *f, int expected, unsigned expected_copies)
{
    struct fixture before;
    memcpy(&before, f, sizeof(before));
    unsigned prior = allocs;
    copies = 0;
    int error = -1;
    struct submission *s = submission_get(&f->cs, &error);
    assert(copies == expected_copies && error == expected);
    assert(allocs == prior + (expected != ENOMEM));
    assert(!memcmp(f, &before, sizeof(before)));
    if (expected) {
        assert(!s);
        ++refusals;
    } else {
        assert(s && s == live);
        assert(s->cs.in.ctx_id == 13 && s->cs.in.bo_list_handle == 23);
        assert(s->cs.in.chunks == LINUX_IOCTL_MIN_PTR + offsetof(struct submission, at));
        assert(s->cs.in.num_chunks == f->cs.in.num_chunks);
        for (unsigned i = 0; i < s->cs.in.num_chunks; ++i) {
            assert(s->at[i] == LINUX_IOCTL_MIN_PTR + offsetof(struct submission, head) +
                    i * sizeof(s->head[0]));
            assert(s->head[i].chunk_id == f->heads[i].chunk_id);
            if (f->heads[i].chunk_id == AMDGPU_CHUNK_ID_IB) {
                assert(s->head[i].chunk_data == LINUX_IOCTL_MIN_PTR +
                        offsetof(struct submission, ib) + i * sizeof(s->ib[0]));
                assert(s->head[i].length_dw == IB_WORDS);
                assert(!memcmp(&s->ib[i], &f->ib[i], sizeof(s->ib[i])));
            } else {
                assert(!memcmp(&s->head[i], &f->heads[i], sizeof(s->head[i])));
            }
        }
        release(s);
        ++passes;
    }
    assert(!live && allocs == frees);
}

int main(void)
{
    struct fixture f;
    prepare(&f, 3);
    no_memory = 1;
    check(&f, ENOMEM, 0);
    no_memory = 0;
    check(&f, 0, 6);
    /* Fail the list, each of three chunk headers and both indirect-buffer
     * descriptors individually. Each failure must allow a clean retry. */
    for (unsigned i = 1; i <= 6; ++i) {
        fail_at = i;
        check(&f, EFAULT, i);
        fail_at = 0;
        check(&f, 0, 6);
    }
    f.cs.in.num_chunks = 0;
    check(&f, EINVAL, 0);
    f.cs.in.num_chunks = XKG_CHUNKS + 1;
    check(&f, EINVAL, 0);
    f.cs.in.num_chunks = XKG_CHUNKS;
    check(&f, 0, 2 * XKG_CHUNKS);

    prepare(&f, 3);
    f.heads[0].length_dw += 1;
    f.heads[1].length_dw = XKG_CHUNK_DWORDS - (2 * IB_WORDS + 1);
    check(&f, 0, 6);
    ++f.heads[1].length_dw;
    check(&f, EINVAL, 6);
    prepare(&f, 3);
    --f.heads[2].length_dw;
    check(&f, EINVAL, 5);
    ++f.heads[2].length_dw;
    ++f.ib[2].va_start;
    check(&f, EINVAL, 6);
    --f.ib[2].va_start;
    f.ib[2].ib_bytes = 0xfffff * 4;
    check(&f, 0, 6);
    f.ib[2].ib_bytes += 4;
    check(&f, EINVAL, 6);
    f.ib[2].ib_bytes = 31;
    check(&f, EINVAL, 6);
    assert(passes == 10 && refusals == 14 && allocs == 23 && frees == allocs);
    printf("CPU submission copy: %u accepted, %u refused, %u allocations released\n",
           passes, refusals, frees);
    return 0;
}
