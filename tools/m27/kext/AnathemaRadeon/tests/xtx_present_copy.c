/* SPDX-License-Identifier: MIT */
/* Exercise the presentation path's fence handling with a simulated scheduler.
 * No real GART bindings, DMA, device registration or wall-clock waits. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include "lkpi/xkpi_screens.h"

enum { PAGE_SHIFT = 12, HZ = 1000, ROW = 4096, WIDTH = 1024, HEIGHT = 768 };
struct ttm_range_mgr_node { struct { uint64_t start; } mm_nodes[1]; };
struct amdgpu_device {
    struct { int *buffer_funcs_ring; bool gtt_window_lock; } mman;
    struct { uint64_t gart_start, vram_start; } gmc;
};
static int ring;
static struct amdgpu_device gpu = { { &ring, false }, { 1ULL << 36, 1ULL << 40 } };
static struct dma_fence { int error; } event;
static unsigned submissions, waits, puts_done;
static long result;
static int signaled_error;
static const uint64_t src = 0x2000, dst = 0x700000;

#define smp_load_acquire(p) (*(p))
#define smp_store_release(p, value) (*(p) = (value))
static void mutex_lock(bool *held)
{
    assert(held == &gpu.mman.gtt_window_lock && !*held);
    *held = true;
}
static void mutex_unlock(bool *held)
{
    assert(held == &gpu.mman.gtt_window_lock && *held);
    *held = false;
}
static int amdgpu_copy_buffer(int *engine, uint64_t from, uint64_t to, uint32_t size,
                              void *resv, struct dma_fence **out, bool direct, bool vm, unsigned flags)
{
    assert(engine == &ring && gpu.mman.gtt_window_lock && submissions == puts_done);
    assert(from == gpu.gmc.gart_start + src + 16 && to == gpu.gmc.vram_start + dst);
    assert(size == ROW * HEIGHT && !resv && !direct && !vm && !flags);
    assert(out && !*out);
    ++submissions;
    event.error = 0;
    *out = &event;
    return 0;
}
static long dma_fence_wait_timeout(struct dma_fence *f, bool interruptible, long timeout)
{
    assert(f == &event && !gpu.mman.gtt_window_lock && submissions == waits + 1);
    assert(!interruptible && timeout == HZ / 2);
    ++waits;
    if (result > 0) f->error = signaled_error;
    return result;
}
static void dma_fence_put(struct dma_fence *f)
{
    assert(f == &event && !gpu.mman.gtt_window_lock && waits == puts_done + 1);
    ++puts_done;
}

#include "present_copy.inc"

static void exercise(long wait_result, int error, int want)
{
    struct source s = { .pages = HEIGHT + 1 };
    NODE(&s).start = src >> PAGE_SHIFT;
    submissions = waits = puts_done = 0;
    result = wait_result;
    signaled_error = error;
    present_dev = &gpu;
    /* Neither a truncated source nor an address inside a screen is a valid copy. */
    assert(xkpi_present_copy(&s, 4100, ROW, WIDTH, HEIGHT, dst) == EINVAL);
    assert(xkpi_present_copy(&s, 16, ROW, WIDTH, HEIGHT, dst + 4) == EINVAL);
    assert(!submissions && !waits && !puts_done && present_dev == &gpu);

    assert(xkpi_present_copy(&s, 16, ROW, WIDTH, HEIGHT, dst) == want);
    assert(submissions == 1 && waits == 1 && puts_done == 1 && !gpu.mman.gtt_window_lock);
    /* A failed wait or a signaled error disables later copies. Dropping
     * the fence reference alone says nothing about outstanding DMA. */
    assert(present_dev == (want ? NULL : &gpu));
    assert(xkpi_present_copy(&s, 16, ROW, WIDTH, HEIGHT, dst) == (want ? ENXIO : 0));
    assert(submissions == (want ? 1u : 2u) && waits == submissions && puts_done == waits);
    assert(!gpu.mman.gtt_window_lock);
}

int main(void)
{
    panel_w = WIDTH;
    panel_h = HEIGHT;
    panel_row = ROW;
    panel_size = ROW * HEIGHT;
    assert(xkpi_screens_plan(&screens, 0x400000, 64ULL << 20, WIDTH, HEIGHT));
    assert(dst == screens.off + screens.room);
    exercise(1, 0, 0);
    exercise(0, 0, ETIMEDOUT);
    exercise(-EINTR, 0, ETIMEDOUT);
    exercise(1, -ECANCELED, EIO);
    puts("Host presentation copies passed success, timeout, negative wait and signaled fence error");
    return 0;
}
