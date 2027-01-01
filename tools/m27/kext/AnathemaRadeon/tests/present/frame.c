/* SPDX-License-Identifier: MIT */
/* Linux host test. The driver writes a RAM page table and the real AMD copy commands.
 * At the submit boundary the CPU interprets them and returns a signaled stub fence. */
#include "amdgpu.h"
#include "amdgpu_job.h"
#include <asm/barrier.h>
/* The kernel's sequentially consistent barrier needs a per-CPU cache line. */
#undef smp_mb
#define smp_mb() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#include "xkpi_present.c"

void use_sdma52(struct amdgpu_device *);
void use_sdma60(struct amdgpu_device *);
void frame_failed(int, const char *);
#define CHECK(c) do { if (!(c)) frame_failed(__LINE__, #c); } while (0)

/* FIRST reserves the first 32 pages. ROOM is the aligned reservation for 2000 x 1080 pixels. */
enum { FIRST = 32, PAGES = 2100, ROOM = 132 * 65536, CHUNK = 4 << 20 };
static struct amdgpu_device gpu;
static struct xkpi_screens slots;
static struct amdgpu_job *job;
static uint32_t ib[26];
static uint64_t table[FIRST + PAGES + 1], pages[PAGES];
static uint8_t input[PAGES][4096], output[4096 + 3 * ROOM + 4096], expected[sizeof(output)];
static unsigned width, height, raw_pitch, size, skip, slot, npages, packets, dwords, completed;
static enum { EMPTY, MAPPED, BUILT, SUBMITTED, WAITED } stage;

int __wrap_xkpi_guard_scanout(uint64_t *a, uint32_t *p, uint32_t *w, uint32_t *h, uint64_t *r)
{
	*a = *r = 0;
	*p = raw_pitch;
	*w = width;
	*h = height;
	return 1;
}

int __wrap_xkpi_desk_state(uint64_t *off, uint64_t *room)
{
	*off = slots.off;
	*room = slots.room;
	return 1;
}

void __wrap_amdgpu_gart_invalidate_tlb(struct amdgpu_device *dev)
{
	const uint64_t flags = AMDGPU_PTE_VALID | AMDGPU_PTE_SYSTEM | AMDGPU_PTE_SNOOPED | AMDGPU_PTE_READABLE;
	CHECK(dev == &gpu && stage == EMPTY);
	for (unsigned i = 0; i < FIRST + PAGES + 1; i++)
		CHECK(table[i] == (i >= FIRST && i < FIRST + npages ? pages[i - FIRST] | flags : 0));
	stage = MAPPED;
}

void __wrap_amdgpu_gart_unbind(struct amdgpu_device *dev, uint64_t off, int n)
{
	CHECK(dev == &gpu && stage == WAITED && off == FIRST * 4096 && n == (int)npages);
	memset(table, 0, sizeof(table));
	stage = EMPTY;
}

int __wrap_amdgpu_job_alloc_with_ib(struct amdgpu_device *dev, struct drm_sched_entity *entity,
    void *owner, size_t bytes, enum amdgpu_ib_pool_type pool, struct amdgpu_job **out)
{
	(void)owner;
	CHECK(dev == &gpu && stage == MAPPED && entity == &gpu.mman.high_pr && pool == AMDGPU_IB_POOL_DELAYED);
	CHECK(bytes == dwords * 4 && dwords <= 24);
	job = kzalloc(sizeof(*job) + sizeof(struct amdgpu_ib), GFP_KERNEL);
	CHECK(job);
	memset(ib, 0x5a, sizeof(ib));
	job->num_ibs = 1;
	job->ibs[0].ptr = ib + 1;
	*out = job;
	stage = BUILT;
	return 0;
}

static uint64_t address(const uint32_t *p) { return p[0] | ((uint64_t)p[1] << 32); }

struct dma_fence *__wrap_amdgpu_job_submit(struct amdgpu_job *j)
{
	CHECK(stage == BUILT && j == job && j->ibs[0].ptr == ib + 1 && j->ibs[0].length_dw == dwords);
	CHECK(ib[0] == 0x5a5a5a5a && ib[dwords + 1] == 0x5a5a5a5a);
	unsigned done = 0;
	for (unsigned i = 0; i < packets; i++) {
		const uint32_t *p = ib + 1 + 7 * i;
		unsigned n = size - done;
		if (n > CHUNK) n = CHUNK;
		CHECK(p[0] == 1 && p[1] == n - 1 && p[2] == 0);
		uint64_t src = address(p + 3) - gpu.gmc.gart_start;
		uint64_t dst = address(p + 5) - gpu.gmc.vram_start - slots.off;
		CHECK(src == FIRST * 4096 + skip + done && dst == slot * slots.room + done);
		/* Each packet can cross many pages. The backing pages are numbered in reverse order. */
		while (n) {
			unsigned offset = src % 4096, span = 4096 - offset;
			if (span > n) span = n;
			uint64_t bank = ((table[src / 4096] & ~4095ULL) - 0x400000000ULL) / 8192;
			CHECK(bank < npages);
			memcpy(output + 4096 + dst, input[bank] + offset, span);
			n -= span;
			done += span;
			src += span;
			dst += span;
		}
	}
	CHECK(done == size);
	for (unsigned i = 7 * packets; i < dwords; i++)
		CHECK(ib[i + 1] == (gpu.sdma.instance[0].burst_nop && i == 7 * packets ? (dwords - i - 1) << 16 : 0));
	stage = SUBMITTED;
	return dma_fence_get_stub();
}

long __real_dma_fence_wait_timeout(struct dma_fence *, bool, long);
long __wrap_dma_fence_wait_timeout(struct dma_fence *f, bool intr, long limit)
{
	CHECK(stage == SUBMITTED && f && !intr && limit == HZ / 2);
	stage = WAITED;
	return __real_dma_fence_wait_timeout(f, intr, limit);
}

static void cycle(unsigned pitch, unsigned room)
{
	struct amdgpu_gtt_mgr *mgr = &gpu.mman.gtt_mgr;
	const unsigned row = 4 * pitch;
	size = row * height;
	packets = (size + CHUNK - 1) / CHUNK;
	dwords = (7 * packets + 7) & ~7u;
	CHECK(xkpi_screens_plan(&slots, 128 << 20, 1 << 30, raw_pitch, height));
	CHECK(slots.n == 3 && slots.off == (128 << 20) && slots.room == room && room <= ROOM && size <= room);
	CHECK(xkpi_present_enable(&gpu));
	memset(output, 0x3c, sizeof(output));
	memset(expected, 0x3c, sizeof(expected));
	for (unsigned frame = 0; frame < 6; frame++) {
		void *cookie = NULL;
		slot = frame % 3;
		skip = slot == 0 ? 0 : slot == 1 ? 12 : 4096;
		npages = (skip + size + 4095) / 4096;
		CHECK(npages <= PAGES);
		gpu.sdma.instance[0].burst_nop = frame >= 3;
		memset(input, 0x94, sizeof(input));
		for (unsigned i = 0; i < npages; i++)
			pages[i] = 0x400000000ULL + 8192ULL * (npages - 1 - i);
		for (unsigned i = 0; i < size; i++) {
			uint8_t value = (i % row < 4 * width ? i ^ (i >> 10) ^ (i >> 19) : i / row) + 37 * frame;
			input[npages - 1 - (skip + i) / 4096][(skip + i) % 4096] = value;
			expected[4096 + slots.room * slot + i] = value;
		}
		uint64_t to = slots.off + slot * slots.room;
		CHECK(!xkpi_present_bind(pages, npages, &cookie) && cookie && stage == MAPPED);
		CHECK(xkpi_present_copy(cookie, skip, row, width, height, to + 4) == EINVAL && stage == MAPPED);
		CHECK(!xkpi_present_copy(cookie, skip, row, width, height, to) && stage == WAITED);
		CHECK(!memcmp(output, expected, sizeof(output)));
		xkpi_present_unbind(cookie);
		CHECK(stage == EMPTY && drm_mm_clean(&mgr->mm));
		kfree(job);
		completed++;
	}
}

void test_frames(int use52)
{
	struct amdgpu_ring *ring = &gpu.sdma.instance[0].ring;
	struct amdgpu_gtt_mgr *mgr = &gpu.mman.gtt_mgr;
	gpu.sdma.num_instances = 1;
	ring->adev = &gpu;
	snprintf(ring->name, sizeof(ring->name), "model %s", use52 ? "5.2" : "6.0");
	if (use52) use_sdma52(&gpu);
	else use_sdma60(&gpu);
	CHECK(gpu.mman.buffer_funcs_ring == ring && ring->funcs && gpu.mman.buffer_funcs);
	/* Synthetic readiness and addresses only. No GPU initialization or scheduler. */
	gpu.gmc.gart_start = 0x1fff00000ULL;
	gpu.gmc.vram_start = 0x5f7f00000ULL;
	gpu.gart.ptr = table;
	gpu.mman.buffer_funcs_enabled = true;
	ring->sched.ready = true;
	mutex_init(&gpu.mman.gtt_window_lock);
	spin_lock_init(&mgr->lock);
	drm_mm_init(&mgr->mm, FIRST, PAGES);
	width = height = 1024;
	raw_pitch = 1024;
	cycle(1024, 4 << 20);  /* exactly one 4 MiB copy */
	width = 1920;
	height = 1080;
	raw_pitch = 2000;
	cycle(1984, 8650752);  /* pitch rounds down, 256 padding bytes per row, three packets */
	CHECK(completed == 12);
	drm_mm_takedown(&mgr->mm);
	mutex_destroy(&gpu.mman.gtt_window_lock);
}
